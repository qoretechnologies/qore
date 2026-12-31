# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file MllpListener.qc MLLP listener support

/*  MllpListener.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

public namespace MllpUtil {
    #! Synchronous TCP/TLS MLLP listener with deterministic shutdown
    public class MllpListener {
        private {
            Socket listener();
            Mutex m();
            Counter listener_done();
            Counter active_clients();
            hash<auto> clients = {};
            int next_client_id = 0;
            string bind_target = "127.0.0.1:0";
            int backlog = 5;
            int port = 0;
            bool tls = False;
            bool running = False;
            bool stopping = False;
            timeout io_timeout = DefaultTimeout;
            int max_frame_size = DefaultMaxFrameSize;
            string encoding = "UTF-8";
            *auto cert;
            *auto key;
            *code<nothing(hash<ExceptionInfo>)> error_handler;
        }

        #! Creates an MLLP listener
        /** Supported options:
            - \c backlog: listener backlog; default 5
            - \c tls: use TLS; requires \c cert and \c key
            - \c cert: server certificate for TLS listeners
            - \c key: server private key for TLS listeners
            - \c timeout: per-message socket I/O timeout; default 30 seconds
            - \c max_frame_size: maximum inbound frame size in bytes
            - \c encoding: HL7 payload encoding; default \c "UTF-8"
            - \c error_handler: code receiving \c hash<ExceptionInfo> for background errors

            @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
                the network cannot create a listener (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)

            @throw PERMISSION-DENIED the target is a UNIX domain socket and the calling code is restricted from the file
                system (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
        */
        constructor(string bind_target = "127.0.0.1:0", *hash<auto> opts = NOTHING) [dom=NETWORK] {
            # a target without a port is a UNIX domain socket, a file that the listener creates: not for a creator
            # restricted from the file system (qore#6943)
            if (bind_target !~ /:[^:]*$/ && SandboxManager::isCallerRestricted(DOM_FILESYSTEM)) {
                throw "PERMISSION-DENIED", sprintf("the UNIX domain socket %y cannot be bound: the calling code is "
                    "restricted from the FILESYSTEM functional domain", bind_target);
            }
            if (bind_target.empty()) {
                throw "MLLP-OPTION-ERROR", "MLLP listener bind target cannot be empty";
            }
            self.bind_target = bind_target;
            applyOptions(opts);
        }

        #! Stops the listener when the object is deleted
        destructor() {
            try {
                stop();
            } catch () {
            }
        }

        #! Starts the listener in a background thread
        /** @param handler code called for each received HL7 v2 message; if it
            returns a string, the string is sent as an MLLP response frame

            @throw MLLP-LISTENER-ERROR the listener is already running, TLS
            setup is incomplete, or the listener cannot be bound or cannot listen
        */
        start(code<*string(string)> handler) {
            AutoLock al(m);
            if (running) {
                throw "MLLP-LISTENER-ERROR", "MLLP listener is already running";
            }
            if (tls) {
                if (!cert || !key) {
                    throw "MLLP-LISTENER-ERROR", "TLS listeners require both cert and key options";
                }
                listener.setCertificate(cert);
                listener.setPrivateKey(key);
            }
            bindListener();
            if (listener.listen(backlog)) {
                listener.close();
                throw "MLLP-LISTENER-ERROR", sprintf("could not listen on MLLP target %s: %s", bind_target,
                    strerror());
            }
            # a UNIX domain socket has no port
            port = listener.getSocketInfo().port ?? 0;
            stopping = False;
            running = True;
            Queue job();
            # the variable keeps the listener: a closure alone does not
            MllpListener me = self;
            job.push(sub () { me.acceptLoop(handler); });
            listener_done.inc();
            on_error {
                listener_done.dec();
                running = False;
                port = 0;
                closeSocketIntern(listener);
            }
            background MllpListener::runThread(job, listener_done);
        }

        #! Stops the listener and waits for listener/client threads to finish
        /** The threads do not hold the listener any more when this method returns.  It can be called in a thread of the
            listener, which cannot wait for its own end: in the message handler, it does not wait for the threads of the
            clients, and in the error handler for a connection that could not be accepted, it waits for no thread

            @param to maximum time to wait for shutdown

            @throw MLLP-LISTENER-ERROR a thread has not ended in time
        */
        stop(timeout to = DefaultCloseTimeout) {
            *Counter current = MllpListenerPriv::current_threads;
            {
                AutoLock al(m);
                # the counters tell if there is anything to wait for: a thread that has closed its socket already can
                # still hold the listener
                stopping = True;
                closeSocketIntern(listener);
                foreach Socket client in (clients.values()) {
                    closeSocketIntern(client);
                }
            }

            if (current === listener_done) {
                return;
            }
            if (listener_done.waitForZero(to)) {
                throw "MLLP-LISTENER-ERROR", "timed out waiting for MLLP listener thread to stop";
            }
            if (current !== active_clients && active_clients.waitForZero(to)) {
                throw "MLLP-LISTENER-ERROR", "timed out waiting for active MLLP client handlers to stop";
            }
        }

        #! Returns True if the listener is running
        bool isRunning() {
            AutoLock al(m);
            return running;
        }

        #! Returns the bound TCP port, 0 for a UNIX domain socket
        int getPort() {
            AutoLock al(m);
            return port;
        }

        #! Returns True if TLS is enabled
        bool isTls() {
            return tls;
        }

        #! Binds the listener socket to the bind target
        /** The target is interpreted as by @ref Qore::Socket::bind() "Socket::bind()": \c "host:port" (a host in
            square brackets or containing a colon is bound as IPv6), otherwise a UNIX domain socket path.  The binding
            methods that raise exceptions are used, so that a failure is reported with its cause, such as a bind
            denied by the network policy of a sandbox, which is not a system error.

            @throw MLLP-LISTENER-ERROR the listener could not be bound
        */
        private bindListener() {
            try {
                *list<*string> target = (bind_target =~ x/^(.*):([^:]*)$/s);
                if (!target) {
                    listener.bindUNIX(bind_target);
                    return;
                }
                string host = target[0] ?? "";
                int family;
                if (host.size() > 2 && host[0] == "[" && host[host.size() - 1] == "]") {
                    host = host.substr(1, -1);
                    family = AF_INET6;
                } else {
                    family = (host =~ /:/) ? AF_INET6 : AF_INET;
                }
                listener.bindINET(host, target[1] ?? "", True, family);
            } catch (hash<ExceptionInfo> ex) {
                throw "MLLP-LISTENER-ERROR", sprintf("could not bind MLLP listener to %s: %s: %s", bind_target,
                    ex.err, ex.desc);
            }
        }

        #! Runs a thread of the listener, which gives up the listener before it reports its end
        /** The code that has stopped the listener can release it, and delete the Program of its class, as soon as the
            thread has reported its end: the thread must not hold the last reference then

            @param job has the call that holds the listener; the thread takes it out in a call of its own, as a frame
            can keep what it has called until it returns
            @param threads counts the thread
        */
        private:internal static runThread(Queue job, Counter threads) {
            on_exit threads.dec();
            # the listener can end in this thread, which must not wait for its own report then
            MllpListenerPriv::current_threads = threads;
            # the call is still there if the thread was cancelled before it took it
            on_exit job.clear();
            MllpListener::runJob(job);
        }

        private:internal static runJob(Queue job) {
            code func = job.get();
            func();
        }

        private acceptLoop(code<*string(string)> handler) {
            on_exit defer_thread_cancel(sub () {
                AutoLock al(m);
                closeSocketIntern(listener);
                running = False;
            });

            while (!isStopping()) {
                try {
                    Socket client = tls ? listener.acceptSSL() : listener.accept();
                    startClient(client, handler);
                } catch (hash<ExceptionInfo> ex) {
                    if (!isStopping()) {
                        reportError(ex);
                    }
                    break;
                }
            }
        }

        private startClient(Socket client, code<*string(string)> handler) {
            int client_id = addClient(client);
            # also in a cancelled thread, which gets no lock: stop() would wait for a thread that never started
            on_error active_clients.dec();
            on_error defer_thread_cancel(sub () { removeClient(client_id); });
            Queue job();
            # the variable keeps the listener: a closure alone does not
            MllpListener me = self;
            job.push(sub () { me.serveClient(client_id, client, handler); });
            background MllpListener::runThread(job, active_clients);
        }

        private serveClient(int client_id, Socket client, code<*string(string)> handler) {
            on_exit defer_thread_cancel(sub () {
                removeClient(client_id);
                closeSocketIntern(client);
            });

            while (!isStopping()) {
                string message;
                try {
                    message = mllp_read_message(client, io_timeout, max_frame_size, encoding);
                } catch (hash<ExceptionInfo> ex) {
                    if (!isStopping() && ex.err != "SOCKET-CLOSED") {
                        reportError(ex);
                    }
                    break;
                }

                try {
                    *string response = call_function(handler, message);
                    if (response) {
                        mllp_send_message(client, response, io_timeout, encoding);
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (!isStopping()) {
                        reportError(ex);
                    }
                    break;
                }
            }
        }

        private applyOptions(*hash<auto> opts) {
            if (exists opts.backlog) {
                if (opts.backlog <= 0) {
                    throw "MLLP-OPTION-ERROR", sprintf("listener backlog must be positive; got %d", opts.backlog);
                }
                backlog = opts.backlog;
            }
            if (exists opts.tls) {
                tls = opts.tls;
            }
            if (opts.timeout) {
                io_timeout = opts.timeout;
            }
            if (exists opts.max_frame_size) {
                validateMaxFrameSize(opts.max_frame_size);
                max_frame_size = opts.max_frame_size;
            }
            if (exists opts.encoding) {
                if (opts.encoding.empty()) {
                    throw "MLLP-OPTION-ERROR", "MLLP payload encoding cannot be empty";
                }
                encoding = opts.encoding;
            }
            if (opts.cert) {
                cert = opts.cert;
            }
            if (opts.key) {
                key = opts.key;
            }
            if (opts.error_handler) {
                error_handler = opts.error_handler;
            }
        }

        private bool isStopping() {
            AutoLock al(m);
            return stopping;
        }

        private int addClient(Socket client) {
            AutoLock al(m);
            int client_id = ++next_client_id;
            clients{string(client_id)} = client;
            active_clients.inc();
            return client_id;
        }

        private removeClient(int client_id) {
            AutoLock al(m);
            remove clients{string(client_id)};
        }

        private reportError(hash<ExceptionInfo> ex) {
            if (error_handler) {
                try {
                    call_function(error_handler, ex);
                } catch () {
                }
            }
        }

        private closeSocketIntern(Socket sock) {
            if (sock.isOpen()) {
                try {
                    sock.close();
                } catch () {
                }
            }
        }
    }
}

#! private namespace
namespace MllpListenerPriv {
#! the counter that counts the current thread, if it is a thread of a listener (see MllpListener::runThread())
thread_local *Counter current_threads;
}
