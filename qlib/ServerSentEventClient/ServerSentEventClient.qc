# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ServerSentEventClient.qc SSE connection client

/*  ServerSentEventClient.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! the ServerSentEventClient namespace contains all the definitions in the ServerSentEventClient module
public namespace ServerSentEventClient {
#! default port for connections
public const SseDefaultPort = 80;

#! ServerSentEvent data event constant
/** The event data has the following key:
    - \c data: the message data
*/
public const EVENT_SSE_DATA = "sse-data-event";

#! ServerSentEvent connection closed event constant
/** This event has no data
*/
public const EVENT_SSE_CLOSED = "sse-closed-event";

#! ServerSentEvent connected event type
/** This event has no data
*/
public const EVENT_SSE_CONNECTED = "sse-connected-event";

#! the main sse client class
/** To use this class, create a @ref ServerSentEventClient::ServerSentEventClient "ServerSentEventClient" object and the call
    @ref ServerSentEventClient::ServerSentEventClient::connect() "ServerSentEventClient::connect()".

    The @ref ServerSentEventClient::ServerSentEventClient::connect() "ServerSentEventClient::connect()" method starts a background
    thread to receive messages, which are then raised as observable events.

    To stop listening for SSE events, call
    @ref ServerSentEventClient::ServerSentEventClient::disconnect() "ServerSentEventClient::disconnect()".

    The @ref ServerSentEventClient::ServerSentEventClient "ServerSentEventClient" class includes support for running in sandboxed
    Program objects with the following parse options set:
    - \c PO_NO_PROCESS_CONTROL: the module declares the \c PROCESS @ref function_domains "functional domain"
      in its module header, so when it is loaded from the module path, the \c "yield" option is not required in
      @ref ServerSentEventClient::ServerSentEventClient::constructor() "ServerSentEventClient::constructor()"
*/
#! The record of the ends of the event threads of a client
/** The event thread holds the client only by a weak reference, and cannot call it once the client's destructor runs in
    another thread (a method call on an object whose destructor runs in another thread is refused, qore#7509); the
    destructor waits for the thread to end, so the thread records its end here, under the client's lock, and wakes the
    waiting thread.

    A thread that ends by calling the client holds a reference to it until the call returns; it is recorded here until
    then, so that the caller of a disconnect() that waited for the thread can release the last reference (qore#9683).
    So is a reconnect thread, from before it is started until it has released the client.

    The records are made with the client's lock and cannot be interrupted, so code that holds this lock for long, which
    a class that inherits the client can do, also delays the end of a cancelled thread.
*/
class SseClientThreadEnd {
    public {
        #! the client's lock
        Mutex m;
        #! the client's condition for the end of its event thread
        Condition tid_cond;
        #! the TIDs of the event threads that ended without clearing the client's TID
        hash<string, bool> ended;
        #! the TIDs of the event threads that cleared the client's TID and still hold a reference to the client
        hash<string, bool> releasing;
        #! the reconnect threads that can hold a reference to the client: key -> TID
        /** the TID of the event thread while it starts the reconnect thread, 0 from then until the thread runs
        */
        hash<string, int> reconnecting;
        #! the last key in \a reconnecting
        int reconnect_seq = 0;
    }

    constructor(Mutex m, Condition tid_cond) {
        self.m = m;
        self.tid_cond = tid_cond;
    }

    #! records that the current thread clears the client's TID in a call of the client; the client's lock is held
    startRelease() {
        releasing{gettid()} = True;
    }

    #! records the end of the current thread, which holds no reference to the client; called on every exit path
    /** Not interrupted by a cancellation of the thread, which would leave the waiting threads waiting forever
    */
    threadEnded() {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            string key = gettid().toString();
            if (releasing{key}) {
                remove releasing{key};
            } else {
                # the client's TID was not cleared: the client could not be called, or the call failed
                ended{key} = True;
            }
            tid_cond.broadcast();
        });
    }

    #! forgets the record of an ended thread that had the TID of a new event thread; the client's lock is held
    threadStarted(int tid) {
        remove ended{tid.toString()};
    }

    #! records a reconnect thread that is about to be started; the client's lock is held
    /** @return the key of the record
    */
    string reconnectStarting() {
        string key = (++reconnect_seq).toString();
        # the start_thread code of the client's user is called in this thread, and can call disconnect()
        reconnecting{key} = gettid();
        return key;
    }

    #! records that the call that starts the reconnect thread has returned; the thread can already run or have ended
    reconnectStarted(string key) {
        AutoLock al(m);
        if (reconnecting{key} == gettid()) {
            reconnecting{key} = 0;
        }
    }

    #! records that the reconnect thread with the given key is the current thread
    reconnectRunning(string key) {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            reconnecting{key} = gettid();
        });
    }

    #! records the end of a reconnect thread, which holds no reference to the client, or that it was not started
    /** Not interrupted by a cancellation of the thread, as threadEnded()
    */
    reconnectEnded(string key) {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            remove reconnecting{key};
            tid_cond.broadcast();
        });
    }

    #! waits until no other thread that cleared the client's TID and no other reconnect thread holds the client; the
    #! client's lock is held
    /** Reconnect threads that are started after this call belong to a later run and are not waited for
    */
    waitReleased() {
        int self_tid = gettid();
        *list<string> pending = keys reconnecting;
        while ((releasing - self_tid.toString())
            || (map True, pending, exists reconnecting{$1} && reconnecting{$1} != self_tid)) {
            tid_cond.wait(m);
        }
    }

    #! returns True and forgets the record if the thread with \a tid ended without calling the client; the client's
    #! lock is held
    bool takeEnded(int tid) {
        string key = tid.toString();
        if (ended{key}) {
            remove ended{key};
            return True;
        }
        return False;
    }
}

#! The start of an event thread, that connect() waits for
class SseEventThreadStart {
    public {
        #! True if the thread runs or has run
        bool running = False;
        #! released once the thread holds the client only by a weak reference, or if it will never run
        Counter started(1);
    }
}

#! The start of an event thread, held by the code that the thread is to run
/** The \c start_thread code of the client's user can return without running that code, now or later, or the thread that
    is to run it can end before it does; the code is then released, and this object with it, so that connect() does not
    wait for the thread forever (qore#9683)
*/
class SseEventThreadCode {
    private:internal {
        #! protects the client: it is taken by the thread or by abandon()
        Mutex cm();
        #! the client; removed by the thread
        *ServerSentEventClient client;
        SseEventThreadStart start;
    }

    constructor(ServerSentEventClient client, SseEventThreadStart start) {
        self.client = client;
        self.start = start;
    }

    destructor() {
        abandon();
    }

    #! called first in the thread: returns the client; nothing if the code has been run already or was abandoned
    *ServerSentEventClient take() {
        *ServerSentEventClient rv;
        # a cancelled thread also takes the client, and ends its records
        defer_thread_cancel(sub () {
            AutoLock al(cm);
            rv = remove client;
            if (rv) {
                start.running = True;
            }
        });
        return rv;
    }

    #! releases the client of a thread that does not run, so that the code does nothing if it is run later
    /** @return False if the thread has taken the client
    */
    bool abandon() {
        bool rv = False;
        defer_thread_cancel(sub () {
            *ServerSentEventClient c;
            {
                AutoLock al(cm);
                c = remove client;
            }
            if (c) {
                # not the last reference: connect() holds the client until it has seen the release
                remove c;
                start.started.dec();
                rv = True;
            }
        });
        return rv;
    }

    #! called by the thread once it holds the client only by a weak reference: connect() can go on
    released() {
        start.started.dec();
    }
}

#! A reconnect thread from its record until its end, held by the code that the thread is to run
/** The \c start_thread code of the client's user can return without running that code, now or later, or the thread that
    is to run it can end before it does; the code is then released, and this object with it, which releases the client
    and ends the record and the thread's count in its run, so that disconnect() does not wait for the thread forever
    (qore#9683)
*/
class SseReconnectThread {
    public {
        ProducerClose::ProducerCloseRun run;
        SseClientRunState state;
    }

    private:internal {
        #! protects the client: it is taken by the thread or by abandon()
        Mutex rm();
        *ServerSentEventClient client;
        SseClientThreadEnd thread_end;
        string key;
        #! the TID of the thread that has taken the client, until it ends
        int tid = 0;
    }

    #! the reconnect thread is recorded with \a key and counted in \a run
    constructor(ServerSentEventClient client, ProducerClose::ProducerCloseRun run, SseClientRunState state,
            SseClientThreadEnd thread_end, string key) {
        self.client = client;
        self.run = run;
        self.state = state;
        self.thread_end = thread_end;
        self.key = key;
    }

    destructor() {
        abandon();
    }

    #! called first in the thread: records it and returns the client; nothing if the thread was abandoned
    *ServerSentEventClient take() {
        *ServerSentEventClient rv;
        defer_thread_cancel(sub () {
            {
                AutoLock al(rm);
                rv = remove client;
            }
            if (rv) {
                tid = gettid();
                run.threadRunning();
                thread_end.reconnectRunning(key);
            }
        });
        return rv;
    }

    #! called at the end of the thread, which holds no reference to the client; does nothing if it did not take it
    ended() {
        if (tid != gettid()) {
            return;
        }
        tid = 0;
        on_exit run.threadEnded();
        thread_end.reconnectEnded(key);
    }

    #! ends the record and the count of a thread that does not run; does nothing if it has taken the client
    abandon() {
        defer_thread_cancel(sub () {
            *ServerSentEventClient c;
            {
                AutoLock al(rm);
                c = remove client;
            }
            if (!c) {
                return;
            }
            # the client's destructor, if this is the last reference, does not wait for the record of its own thread
            thread_end.reconnectRunning(key);
            remove c;
            thread_end.reconnectEnded(key);
            run.threadNotStarted();
        });
    }
}

#! The state of a run of a client that its close request sets (qore#8815)
/** Each connect() makes a run with a state of its own, so that the close request of a run stops only that run, also
    when the host makes it after the run has ended and a new run has been started
*/
class SseClientRunState {
    public {
        #! set by the close request of the run: its event and reconnect threads stop, and no reconnect is made
        bool stop = False;
    }

    private:internal {
        #! the lock of the state; never held across I/O or a call of other code
        Mutex sm();
        #! the cancellation scope of the run's connect in progress, if any
        *CancellationScope scope;
    }

    #! The close request: stops the run's threads, and ends the HTTP request of a connect in progress at once
    signal() {
        *CancellationScope s;
        {
            AutoLock al(sm);
            stop = True;
            s = remove scope;
        }
        if (s) {
            # CancellationScope::cancel() returns False (never throws) for an already-released scope
            s.cancel("the client was closed by its host");
        }
    }

    #! Registers the cancellation scope of a connect of the run, made in the calling thread
    /** @return False if the run is closing: the connect is not made
    */
    bool setScope(CancellationScope s) {
        AutoLock al(sm);
        if (stop) {
            return False;
        }
        scope = s;
        return True;
    }

    #! Removes the cancellation scope of a connect that has ended
    clearScope() {
        AutoLock al(sm);
        remove scope;
    }
}

public class ServerSentEventClient inherits Logger::LoggerWrapper, ConnectionProvider::OptionHelper,
        DataProvider::DelayedObservable {
    public {
        #! Data serialization support
        const DataSerializationSupport = {
            "json": True,
            "none": True,
        };

        #! Default socket I/O operation timeout: 15 seconds
        const DefaultTimeout = 15s;

        #! Client version
        const Version = "1.0";

        #! default user agent string for HTTP requests
        const DefaultUserAgent = sprintf("Qore-SSE-Client/%s", ServerSentEventClient::Version);

        #! Max reconnect retries; negative numbers = infinite
        const MaxReconnectRetries = -1;

        #! Reconnect retry delay
        const ReconnectDelay = 2s;
    }

    private {
        Mutex m();
        Condition sleep_cond();
        #! serializes the connects; held across the HTTP request of a connect, which \c m is not (qore#8815)
        Mutex connect_m();
        #! the run and run state of each reconnect thread, by TID; protected by \c m (qore#8815)
        hash<string, list<auto>> reconnect_runs = {};
        #! states of connects in progress that have not yet published as \c run_state, keyed by a monotonic ID;
        #! protected by \c m so requestCloseRun() signals them and a disconnect() between registration and publication
        #! is never lost (qore#8815)
        hash<string, SseClientRunState> pending_states = {};
        #! monotonic key counter for \c pending_states; protected by \c m
        int pending_seq = 0;
        HTTPClient hc;
        bool stop;

        #! Request Last-Event-Id when connecting
        string last_event_id;

        #! Flag indicating chunked transfer encoding
        bool chunked;

        #! The content encoding used by the server
        *string content_encoding;

        timeout timeout_ms = DefaultTimeout;

        #! Reconnect flag
        bool reconnect = False;

        #! TID of the event thread; only changed in the log
        /** Threads can wait for it to be cleared using tid_waiting and tid_cond
        */
        int tid;

        #! Event thread waiting count
        int tid_waiting;

        #! Event thread condition variable
        Condition tid_cond();

        #! The record of the event threads that ended without being able to call this object (qore#7509)
        SseClientThreadEnd thread_end;

        #! the test hook that the event thread calls when it has reported its end (see dbgSetThreadEndHook())
        static *code<nothing()> dbg_thread_end_hook;

        #! the test hook that the event thread calls before each iteration of its loop (see dbgSetLoopHook())
        static *code<nothing()> dbg_loop_hook;

        #! the test hook that the event thread calls after it read an event, before it delivers it (see
        #! dbgSetEventHook())
        static *code<nothing()> dbg_event_hook;

        #! the test hook that a reconnect thread calls before each attempt (see dbgSetReconnectHook())
        static *code<nothing()> dbg_reconnect_hook;

        #! the test hook that the event thread calls around its reads (see dbgSetReadHook())
        static *code<nothing(string)> dbg_read_hook;

        #! the test hook called at connect/reconnect race points (see dbgSetConnectHook())
        static *code<nothing(string)> dbg_connect_hook;

        #! Unique sse connection ID; -1 when not connected
        int cid = -1;

        #! callable object to yield the current thread's execution
        *code<nothing()> yield;
        #! callable value to start a new thread; must take a callable object as a parameter and return an integer TID
        *code<int(code<nothing()>)> start_thread;

        #! Total number of connections made
        int num_connects;

        #! URL string
        string url;

        #! Flag for a user-initiated reconnect
        bool do_reconnect;

        #! data serialization option: json or none
        string serialization;

        #! HTTP method for the SSE request (default: GET)
        string method = "GET";

        #! Request body for non-GET requests
        *data request_body;

        #! Optional AsyncAPI validator
        *AsyncApi::AsyncApi3Schema asyncapi_validator;

        #! AsyncAPI channel name for validation
        *string asyncapi_channel;

        #! Connection sequence
        static Sequence seq();

        #! The options the object was created with
        hash<auto> saved_opts;

        #! Lower-case names of headers declared sensitive for this client
        hash<string, bool> sensitive_headers = {};

        #! Lower-case names of headers redacted in logged request headers (qore#9536)
        hash<string, bool> redacted_headers = {};

        #! Lower-case names of headers whose credential-derived values are scrubbed from error logs and exceptions
        #! (qore#9536)
        hash<string, bool> redacted_value_headers = {};

        #! The producer close contract of the client (qore#8815)
        ProducerClose::ProducerCloseControl close_ctl;

        #! The current run of the producer close contract, if any
        *ProducerClose::ProducerCloseRun close_run;

        #! The state of the current run
        SseClientRunState run_state();

        #! Event disposition code: continue processing event loop
        const SSEEDC_CONTINUE = 1;

        #! Event disposition code: break event loop
        const SSEEDC_BREAK = 2;
    }

    private:internal {
        #! The identity of the object that the constructor created (qore#9608)
        /** The destructor stops the event thread and disconnects the client only for this object: a copy has the
            members of the original, also this one, but another identity, so
            the destructor of a copy never disconnects the original or waits for its event
            thread
        */
        *string holder_id;
    }

    #! Creates the ServerSentEvent client object from the arguments
    /** @par Example:
        @code{.py}
%requires DataProvider
class EventPrinter inherits DataProvider::Observer {
    update(string event_type, hash<auto> payload) {
        if (event_type == EVENT_SSE_DATA) {
            printf("SSE event: %y\n", payload);
        }
    }
}

ServerSentEventClient sse({
    "url": "sse://example.com:8080/path",
});
sse.registerObserver(new EventPrinter());
        @endcode

        @param opts an option hash for the @ref Qore::HTTPClient::constructor(hash<auto>) "HTTPClient constructor"
        (the client sends <tt>Accept: text/event-stream</tt> unless its \c headers option gives an \c Accept header)
        plus the following keys:
        - \c last_event_id: Request to the server to resend messages starting after this ID
        - \c logger: an optional @ref Qore::Logger::LoggerInterface "LoggerInterface" object for internal logging
        - \c reconnect: try to reconnect when the connection is closed or lost (default @ref False)
        - \c yield: an options @ref closure "closure" or @ref call_reference "call reference" for yielding the
            current thread's execution to another thread (default value: \c thread_yield())
        - \c asyncapi: a string URL or file path to an AsyncAPI schema to load for automatic validation of
          deserialized event data
        - \c validator: an @ref AsyncApi::AsyncApi3Schema "AsyncApi3Schema" object to use for automatic
          validation of deserialized event data; this takes precedence over \c asyncapi
        - \c asyncapi_channel: the AsyncAPI channel name to use with \c asyncapi or \c validator; required when
          either validation option is configured
        - \c sensitive_headers: a list of names of further headers whose values are credentials, matched without
          regard to case; their values are stripped on cross-origin redirects and redacted in connection error logs
          and exceptions (since %ServerSentEventClient 1.3)
        - \c redacted_headers: a list of names of further headers whose values are redacted in logged request
          headers, matched without regard to case, without changing which headers are sent on the wire
          (since %ServerSentEventClient 1.3)
        - \c redacted_value_headers: a list of names of further headers whose credential-derived request values are
          scrubbed wherever echoed in connection error logs and exceptions, without redacting response keys of the
          same name or changing which headers are sent on the wire (since %ServerSentEventClient 1.3)

        @throw SSE-ERROR unknown scheme, missing 'url' key in option hash; invalid option value

        @note In the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from the network cannot
            call it (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    constructor(hash<auto> opts) [dom=NETWORK] {
        holder_id = get_object_unique_hash(self);
        constructorInit(opts);
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that the event thread calls before each iteration of its loop; a debug build of the library only
    /** For tests: the event thread holds its client only by a weak reference there, so a test can release the last
        reference to the client meanwhile (qore#7509).  The hook is process-wide (it is called by the event threads of
        every client in the process), so only trusted code with process control can set it, and the method exists only
        in a debug build of the library

        @param hook the hook, called in the event thread, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetLoopHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the loop hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("loop hook");
        dbg_loop_hook = hook;
    }

    #! Sets the test hook that the event thread calls after it read an event and before it delivers it; a debug build
    #! of the library only
    /** For tests of the close contract (qore#8815): a close request made in the hook arrives between the read of an
        event and its delivery.  Process-wide, with the restrictions of dbgSetLoopHook()

        @param hook the hook, called in the event thread, or @ref nothing to remove it
    */
    static dbgSetEventHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the event hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("event hook");
        dbg_event_hook = hook;
    }

    #! Sets the test hook that the event thread calls around its reads; a debug build of the library only
    /** For tests of a stop during a read (qore#9828): the hook is called with \c "before-wait" before the thread waits
        for data, with \c "before-read" when there is data to read, and with \c "error-raised" when an exception ended
        the reads and has not been logged yet.  Process-wide, with the restrictions of dbgSetLoopHook()

        @param hook the hook, called in the event thread, or @ref nothing to remove it
    */
    static dbgSetReadHook(*code<nothing(string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the read hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("read hook");
        dbg_read_hook = hook;
    }

    #! Sets the test hook that a reconnect thread calls before each attempt; a debug build of the library only
    /** For tests of the close contract (qore#8815): the hook holds a reconnect thread while the client gets a new run.
        Process-wide, with the restrictions of dbgSetLoopHook()

        @param hook the hook, called in the reconnect thread, or @ref nothing to remove it
    */
    static dbgSetReconnectHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the reconnect hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("reconnect hook");
        dbg_reconnect_hook = hook;
    }

    #! Sets the test hook called at connect/reconnect race points; a debug build of the library only
    /** For tests of the close contract (qore#8815): holds a reconnect thread before \c connect_m or
        \c reconnectPreamble(), an ending event thread before \c startReconnect(), or a connect between run
        registration and publication.  Process-wide, with the restrictions of dbgSetLoopHook()

        @param hook the hook, called with a stage name, or @ref nothing to remove it
    */
    static dbgSetConnectHook(*code<nothing(string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the connect hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("connect hook");
        dbg_connect_hook = hook;
    }

    #! Sets the test hook that an event thread calls when it has reported its end; a debug build of the library only
    /** For tests of the release of a client after disconnect() (qore#9683): holds the event thread after disconnect()
        can return.  Process-wide, with the restrictions of dbgSetLoopHook()

        @param hook the hook, or @ref nothing to remove it
    */
    static dbgSetThreadEndHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the thread end hook of server-sent event clients", hook);
        ServerSentEventClient::dbgCheckProcessControl("thread end hook");
        dbg_thread_end_hook = hook;
    }

    #! Checks that the caller may set a process-wide test hook: process control is not restricted
    private static dbgCheckProcessControl(string what) {
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the " + what + " of server-sent event clients from a context "
                "with restricted process control";
        }
    }
    #! @endcond
%endif

    #! Code that a sandbox restricts cannot copy a client
    /** A copy shares the connection, the event thread state and the locks of the original and could outlive the
        original; code that a sandbox does not restrict copies a client as before.  The destructor of a copy
        does nothing (qoretechnologies/qore#9608)

        @throw COPY-ERROR the running code is restricted by a sandbox (see
        @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()"), as is any code in a method of an
        object that such code created, so that the host cannot copy such an object either
    */
    copy() {
        if (SandboxManager::isRestricted()) {
            throw "COPY-ERROR", sprintf("a %s cannot be copied in code that a sandbox restricts", self.className());
        }
    }

    #! disconnects the connection and stops the event thread if connected; the destructor of a copy does nothing
    #! (qore#9608)
    destructor() {
        if (get_object_unique_hash(self) != holder_id) {
            return;
        }
        if (reconnect) {
            reconnect = False;
        }
        requestCloseRun();
        disconnectIntern(True);
    }

    #! Called when all observers have been added to the object
    /** This method is meant to trigger event generation
    */
    observersReady() {
        start();
    }

    #! Called to stop generating events
    /** Disconnects from the server
    */
    stopEvents() {
        disconnect();
    }

    #! Returns the data serialization value (\c "none", \c "json")
    string getSerialization() {
        return serialization;
    }

    #! Returns the options the object was created with
    /** @return the options passed to the constructor, with the \c logger option reflecting the logger that this client
        currently has (or omitted if the logger was removed); code that is sandboxed or restricted from external
        information gets the \c logger option in a @ref Logger::RestrictedLogger "RestrictedLogger", with which it can
        log but not change the logger (see @ref Logger::LoggerWrapper::getLoggerForCaller()
        "LoggerWrapper::getLoggerForCaller()"), as with \c RestClient::getConstructorOptions()

        @since
        - ServerSentEventClient 1.1
        - ServerSentEventClient 1.5 sandboxed code gets the \c logger option in a
          @ref Logger::RestrictedLogger "RestrictedLogger"
        - ServerSentEventClient 1.12 \c logger reflects the current logger (or is omitted if removed)
    */
    hash<auto> getConstructorOptions() {
        hash<auto!> rv = saved_opts;
        # the immediate caller is read in this method, as the check needs the frame of its caller
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        # return the logger that this client has now (or omit it if removed), not the one its constructor got
        # (qore#10044); restricted code gets the logger only in a RestrictedLogger (see getLoggerForCaller())
        *LoggerInterface current_logger = Logger::LoggerWrapper::getLoggerForCaller(logger, caller);
        if (current_logger) {
            rv.logger = current_logger;
        } else {
            remove rv.logger;
        }
        return rv;
    }

    #! Returns an asynchronous client created with the options and the data serialization of this client
    /** The new client gets all the options of this client, including the logger that this client currently has (or
        none if it was removed), which it holds in a @ref Logger::RestrictedLogger "RestrictedLogger" for code that
        @ref getConstructorOptions() gives the logger to in one

        @return an asynchronous client created with the options and the data serialization of this client

        @since ServerSentEventClient 1.3
    */
    ServerSentEventClientIo createAsyncClient() {
        hash<auto!> opts = saved_opts + {
            "data": serialization,
        };
        # read once, as another thread can replace or remove the logger
        *LoggerInterface current_logger = logger;
        if (current_logger) {
            opts.logger = current_logger;
        } else {
            remove opts.logger;
        }
        # a restricted caller's async client holds the logger in a RestrictedLogger (see
        # LoggerWrapper::restrictLogger()); the calling code decides, also when library code calls this method
        return new ServerSentEventClientIo(Logger::LoggerWrapper::restrictLogger(opts));
    }

    #! Sets an AsyncAPI validator for received SSE event data
    /** @param validator the AsyncAPI schema validator
        @param channel the channel name to use for validation

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the client
    */
    setAsyncApiValidator(AsyncApi::AsyncApi3Schema validator, string channel) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the AsyncAPI validator of");
        asyncapi_validator = validator;
        asyncapi_channel = channel;
    }

    #! Returns the current AsyncAPI validator, if any
    *AsyncApi::AsyncApi3Schema getAsyncApiValidator() {
        return asyncapi_validator;
    }

    #! Returns the current AsyncAPI channel name, if any
    *string getAsyncApiChannel() {
        return asyncapi_channel;
    }

    #! Clears the AsyncAPI validator
    /** @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the client
    */
    clearAsyncApiValidator() {
        SandboxManager::checkObjectOwnedByCaller(self, "change the AsyncAPI validator of");
        remove asyncapi_validator;
        remove asyncapi_channel;
    }

    #! returns the URL given in the constructor
    string getUrl() {
        return url;
    }

    #! Returns a "safe" URL, without any password info
    string getSafeUrl() {
        return hc.getSafeURL() ?? "";
    }

    #! returns the unique connection ID
    int getConnectionId() {
        return cid;
    }

    #! returns a hash of URL scheme information for URL schemes supported by this object
    hash<auto> getSchemes() {
        return SseSchemes;
    }

    #! Returns the value of the reconnect flag
    bool getReconnect() {
        return reconnect;
    }

    #! Connects to the sse server
    /** @par Example:
        @code{.py}
%requires DataProvider
class EventPrinter inherits DataProvider::Observer {
    update(string event_type, hash<auto> payload) {
        if (event_type == EVENT_SSE_DATA) {
            printf("SSE event: %y\n", payload);
        }
    }
}

ServerSentEventClient sse({
    "url": "sse://example.com:8080/path",
});
sse.registerObserver(new EventPrinter());
sse.connect();
        @endcode

        This method starts a background thread to receive messages, which are rasied as observable events.  If the
        server disconnects the SSE connection, the event thread also terminates and the ServerSentEventClient
        object will be in a disconnected state.

        To stop listening for SSE events, call
        @ref ServerSentEventClient::ServerSentEventClient::disconnect() "ServerSentEventClient::disconnect()".

        If this method is called while a connection is already in progress, then the existing connection is first
        implicitly disconnected.

        Each connect is a run of the producer close contract (see @ref serversenteventclient_close): it is registered
        with the host, if any, before the connection is made; the client's automatic reconnects belong to the same
        run

        @param opts a hash with the following keys:
        - \c hdr: (optional) a @ref hash_type "hash" giving header values for the connection request to the SSE
          server
        @param info a @ref reference_type "reference" to a hash which will be set to information about the call setup

        @return a hash with information about the HTTP response from the HTTP server corresponding to the
        return value of @ref Qore::Socket::readHTTPHeader()

        @throw SSE-ERROR the option hash is missing either the 'url' key or there is type error in the option hash;
        the method was called from an event callback of the client (it would make a connection while the event thread
        reads the current one), or the client was closed while it was connecting: the host's close request or
        disconnect() was made before or during the HTTP request of the connect, which it ends at once (the error of
        the ended request is the exception's argument)
        @throw LOCK-ERROR (with Qorus; any exception of the host's registration) the host is closing and refuses the
        run
    */
    hash<auto> connect(*hash<auto> opts, *reference<hash<auto>> info) {
        return connectIntern(opts, \info);
    }

    #! returns @ref True "True" if the connection is currently open and active, @ref False "False" if not
    bool isOpen() {
        m.lock();
        on_exit m.unlock();

        clearEndedThreadUnlocked();
        return hc.isOpen();
    }

    #! Initiate a server reconnect immediately
    /** @return True if the reconnect was started
    */
    bool reconnect() {
        AutoLock al(m);

        clearEndedThreadUnlocked();
        if (!tid) {
            return False;
        }
        # called from the event thread or from an event callback of the client, the reconnect is only requested: the
        # caller would wait for itself
        bool in_run = (tid == gettid()) || (close_run && close_run.inRun());

        if (!reconnect) {
            reconnect = True;
        }

        # check if already reconnecting
        if (!stop && !do_reconnect) {
            do_reconnect = True;
            # wake up any sleeping threads
            sleep_cond.broadcast();
        }
        # wait for the event thread to terminate
        if (!in_run) {
            waitTidCleared(tid);
        }

        return True;
    }

    #! Disconnects the event stream
    /** Stops the event thread and waits for it to terminate, and stops a reconnect in progress; called from the event
        thread or from an event callback of the client, the client is only told to stop.

        When this method returns otherwise, the event thread and a reconnect thread have released the client, so the
        caller can release the last reference to it.  It therefore also waits for the calls that these threads are
        making for the client: event callbacks (also the connected event of a reconnect), log messages, and the
        \c start_thread code; the caller must not hold a lock that this code needs.

        The current run of the producer close contract is closed (see @ref serversenteventclient_close): no data
        event is raised after this call, and no reconnect is made
    */
    disconnect() {
        # do not reconnect if an explicit disconnect is called
        if (reconnect) {
            reconnect = False;
        }

        requestCloseRun();
        disconnectIntern();
    }

    #! Returns @ref True if the client is reconnecting
    bool isReconnecting() {
        return num_connects && !isOpen();
    }

    #! Returns information about the current connection
    /** @returns a hash with the following keys:
        - \c cid: the ServerSentEvent client connection ID
        - \c num_connects: how many times has the client connected to the server
        - \c peer: numeric information about the connected server socket (see
          @ref Qore::Socket::getPeerInfo() "Socket::getPeerInfo(False)")
        - \c socket: numeric information about the connected local socket (see
          @ref Qore::Socket::getSocketInfo() "Socket::getSocketInfo(False)")
    */
    *hash<auto> getConnectionInfo() {
        # use += to keep "hash<auto>"
        hash<auto> rv += {
            "cid": cid,
            "num_connects": num_connects,
        };
        try {
            rv += {
                "peer": hc.getPeerInfo(False),
                "socket": hc.getSocketInfo(False),
            };
        } catch (hash<ExceptionInfo> ex) {
            # ignore exceptions when not connected and return NOTHING
        }
        return rv;
    }

    #! Returns any username set for the connection
    /** @return any username set for the connection
    */
    *string getUsername() {
        return hc.getUsername();
    }

    #! Returns any password set for the connection
    /** @return any password set for the connection
    */
    *string getPassword() {
        return hc.getPassword();
    }

    #! Connects and starts receiving messages
    private start() {
        hash<auto> info;
        try {
            connect(NOTHING, \info);
        } catch (hash<ExceptionInfo> ex) {
            logError("Failed to connect to HTTP server: %s", http_get_masked_exception_string(ex));
            rethrow;
        }
    }

    #! Connects to the sse server
    private hash<auto> connectIntern(*hash<auto> opts, *reference<hash<auto>> info, *bool reconnect) {
        if (opts.hdr && opts.hdr.typeCode() != NT_HASH) {
            raiseError("option hash to ServerSentEventClient::connect() 'hdr' key not assigned to a hash; type "
                "received: %y", opts.hdr.fullType());
        }

        # the run of the connection (qore#8815): a connect made by the caller opens a run, a reconnect belongs to the
        # current run
        ProducerClose::ProducerCloseRun run;
        SseClientRunState state;
        *string pending_key;
        # also in a cancelled thread, which gets no lock
        on_exit if (exists pending_key) {
            defer_thread_cancel(sub () {
                AutoLock al(m);
                remove pending_states{pending_key};
            });
        }
        if (!reconnect) {
            {
                AutoLock al(m);
                # the TID of an event thread that has ended can be that of the calling thread
                clearEndedThreadUnlocked();
                if ((tid && tid == gettid()) || (close_run && close_run.inRun())) {
                    raiseError("%s::connect() cannot be called from an event callback of the client", self.className());
                }
            }
            # the previous run is closed: its reconnect thread, if any, stops
            requestCloseRun();
            state = new SseClientRunState();
            # register the state before close_ctl.open() so any disconnect() or later connect() that lands during or
            # after registration signals it before run_state/close_run are published (qore#8815 s6)
            {
                AutoLock al(m);
                pending_key = (++pending_seq).toString();
                pending_states{pending_key} = state;
            }
            # registered with the host before the connection is made, so that a host that is closing refuses it with
            # its own error, and nothing is connected
            run = close_ctl.open(ServerSentEventClient::closeRequestFactory(state, m, sleep_cond));
            # the run's event thread is counted before it is started; nothing but its threads keeps the run open, so
            # it completes when the last of its event and reconnect threads has ended
            bool counted;
            {
                # also if the calling thread is cancelled here
                on_exit run.finish();
                counted = run.threadStarted();
            }
            if (!counted) {
                raiseError("the client for %y was closed while it was connecting", mask_diagnostic_url(hc.getSafeURL() ?? ""));
            }
        } else {
            # a reconnect belongs to the run of its reconnect thread: a thread of a run that is closing or that a
            # connect() has replaced makes no connection (qore#8815)
            AutoLock al(m);
            *list<auto> rr = reconnect_runs{gettid()};
            run = rr ? rr[0] : close_run;
            state = rr ? rr[1] : run_state;
            if (state.stop || run != close_run || !run.threadStarted()) {
                raiseError("the client for %y was closed while it was reconnecting", mask_diagnostic_url(hc.getSafeURL() ?? ""));
            }
        }
        string closed_desc = reconnect ? "reconnecting" : "connecting";
        # the counted event thread was not started
        bool thread_started;
        on_error {
            if (!thread_started) {
                run.threadNotStarted();
            }
        }
        # test hook (a debug build of the library only): between run registration / reconnect check and connect_m
        # (see dbgSetConnectHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connect_hook) {
            call_function(dbg_connect_hook, reconnect ? "reconnect-before-lock" : "after-register");
        }

        hash<auto> h;
        # the event thread raises the stream's events only once the connected event has been raised below, on every
        # exit path; otherwise the connected event could follow the first data event
        Counter connected(1);
        on_exit connected.dec();
        # one connect at a time; its HTTP request is made without m, so that the close request and the client's
        # other methods never wait for the server (qore#8815)
        connect_m.lock();
        on_exit connect_m.unlock();
        {
            AutoLock al(m);
            # check stop and run ownership BEFORE any disconnect, so a stale reconnect thread or a closed connect
            # never tears down a newer run's connection (qore#8815 B5)
            if (state.stop || (reconnect && run != close_run)) {
                raiseError("the client for %y was closed while it was %s", mask_diagnostic_url(hc.getSafeURL() ?? ""), closed_desc);
            }
            if (hc.isOpen() || (tid && tid != gettid())) {
                disconnectUnlocked();
                # waitTidCleared() releases m while waiting for the previous event thread: re-check before publishing
                if (state.stop || (reconnect && run != close_run)) {
                    raiseError("the client for %y was closed while it was %s", mask_diagnostic_url(hc.getSafeURL() ?? ""), closed_desc);
                }
            }
            if (exists pending_key) {
                remove pending_states{pending_key};
                remove pending_key;
            }
            run_state = state;
            close_run = run;
        }

        # the close request of the run ends the HTTP request at once through the scope; an error of a connect whose
        # run is closing is reported as such
        {
            CancellationScope scope();
            # released before anything else is done, the state's lock included: its request is raised at every
            # cancellation point (a lock too) until then; a close request made after the release finds it released
            on_exit {
                scope.release();
                defer_thread_cancel(\state.clearScope());
            }
            if (!state.setScope(scope)) {
                raiseError("the client for %y was closed while it was %s", mask_diagnostic_url(hc.getSafeURL() ?? ""), closed_desc);
            }
            try {
                h = connectUnlocked(opts.hdr, opts.method ?? method,
                    exists opts.body ? opts.body : request_body, \info, reconnect);
            } catch (hash<ExceptionInfo> ex) {
                if (state.stop) {
                    scope.release();
                    defer_thread_cancel(\state.clearScope());
                    disconnectQuiet();
                    # the original error is the argument: a failure that raced the request can still be diagnosed
                    throw "SSE-ERROR", sprintf("the client for %y was closed while it was %s", mask_diagnostic_url(hc.getSafeURL() ?? ""),
                        closed_desc), ex;
                }
                rethrow;
            }
        }

        {
            m.lock();
            on_exit m.unlock();

            # a request made after the HTTP request: the connection is not used
            if (state.stop) {
                disconnectQuiet();
                raiseError("the client for %y was closed while it was %s", mask_diagnostic_url(hc.getSafeURL() ?? ""), closed_desc);
            }
            # nothing reads the stream if the event thread does not run
            on_error {
                clearTid();
                disconnectQuiet();
            }

            # Spawn the event loop on a background thread holding only a
            # WEAK reference to this client.  Both spawn paths
            # (@c background and @ref start_thread) go through the same
            # static @ref makeEventLoopClosure factory — closures created
            # inside a static method have no implicit @c self capture, so
            # the returned callable holds @c self only via the captured
            # @c w parameter.  When invoked, the closure body immediately
            # consumes @c w (via @c remove) by passing it to
            # @ref runEventLoop, which then converts it to a weak ref via
            # @c := remove.  The @ref Counter ensures the caller does not
            # return from @ref start until the strong→weak conversion is
            # complete, or the closure was released without having been run
            # (see SseEventThreadStart): no reference to it is kept here.
            SseEventThreadStart start();
            SseEventThreadCode thread_code(self, start);
            code<nothing()> fn = ServerSentEventClient::makeEventLoopClosure(thread_code, connected, thread_end, run,
                state);
            int new_tid;
            try {
                new_tid = start_thread ? start_thread(fn) : background fn();
            } catch (hash<ExceptionInfo> ex) {
                # the code can still be held; a thread that runs it already ends its own count
                defer_thread_cancel(sub () {
                    if (!thread_code.abandon()) {
                        thread_started = True;
                        state.signal();
                    }
                });
                rethrow;
            }
            updateTid(new_tid);
            try {
                remove fn;
                # only the code that the thread is to run holds it from here, so that its release ends the wait
                thread_code := remove thread_code;
                start.started.waitForZero();
            } catch (hash<ExceptionInfo> ex) {
                # the calling thread was cancelled: the code can still be run, unless it is abandoned here; a thread
                # that runs it already ends its own count
                defer_thread_cancel(sub () {
                    try {
                        thread_code.abandon();
                    } catch (hash<ExceptionInfo> ex1) {
                        # the code has been released: it has been run, or never will be
                    }
                    if (start.running) {
                        thread_started = True;
                        state.signal();
                    }
                });
                rethrow;
            }
            if (!start.running) {
                raiseError("the event thread of the client for %y did not run: the \"start_thread\" code or its "
                    "thread released the code that it was given", mask_diagnostic_url(hc.getSafeURL() ?? ""));
            }
            thread_started = True;
        }

        logDebug("Connected; SSE I/O thread TID %d; raising connected event: %y", tid,
            map {$1.key: $1.value.observer.className()}, observer_map.pairIterator());
        # a callback of the run, so that disconnect() called from it does not wait for the event thread, which waits
        # for this event; not raised once the run is closing
        if (run.enter()) {
            on_exit run.leave();
            notifyObservers(EVENT_SSE_CONNECTED, {});
        }
        return h;
    }

    #! Asks the current run to close and stops its threads without waiting (qore#8815)
    private requestCloseRun() {
        *ProducerClose::ProducerCloseRun run;
        list<SseClientRunState> states = ();
        {
            AutoLock al(m);
            states += run_state;
            if (pending_states) {
                states += pending_states.values();
            }
            run = close_run;
        }
        # ends the HTTP request of a connect in progress, and stops any connect that has registered its run but has
        # not yet published it
        map $1.signal(), states;
        {
            AutoLock al(m);
            sleep_cond.broadcast();
        }
        # the close request runs outside of the lock: the run's completion can call the host, which can release the
        # client
        if (run) {
            run.requestClose();
        }
    }

    #! Closes the connection that a connect made for a run that is closing; errors are ignored
    private disconnectQuiet() {
        try {
            hc.disconnect();
        } catch (hash<ExceptionInfo> ex) {
            # the connection is closed in any case
        }
    }

    #! Returns the code that makes the close request of a run (qore#8815)
    /** The request is the client's code, which the host calls: it stops the run's event and reconnect threads without
        waiting, and refers to the run's state only, never to the client
    */
    private static code<code<nothing()>(ProducerClose::ProducerCloseRun)> closeRequestFactory(SseClientRunState state,
            Mutex m, Condition sleep_cond) {
        return code<nothing()> sub (ProducerClose::ProducerCloseRun run) {
            return sub () {
                run.requestClose(sub () {
                    # the run's own state: a run started after this one is not stopped; the HTTP request of a connect
                    # in progress ends at once, and m is never held across a request, so the signal does not wait
                    state.signal();
                    AutoLock al(m);
                    sleep_cond.broadcast();
                });
            };
        };
    }

    #! Disconnects the event stream
    /** Whenever an event thread is running on behalf of this client (@c tid
        is set), this method unconditionally stops it.  Historically this
        was gated on @c hc.isOpen(), but a client using the conn_mgr
        streaming channel does not keep the legacy HTTPClient socket open —
        so that guard left dangling event threads that nothing else could
        stop.  @a destroy is still honoured for the "already disconnected
        but reconnecting" edge case so the destructor never skips the
        wait.
    */
    private disconnectIntern(*bool destroy) {
        AutoLock al(m);
        disconnectInternUnlocked();
        # an event thread that has cleared its TID and a reconnect thread can still hold the client: the caller can
        # release the last reference once they do not (qore#9683); a callback of the run is not made to wait, as the
        # thread can wait for it
        if (!close_run || !close_run.inRun()) {
            thread_end.waitReleased();
        }
    }

    #! Disconnects the event stream; must be called with \c m held
    private disconnectInternUnlocked() {
        clearEndedThreadUnlocked();
        # called from an event callback of the client in a thread that is not the event thread (the connected event
        # raised by connect()), the event thread is only told to stop: it waits for the callback to return
        if (tid && tid != gettid() && close_run && close_run.inRun()) {
            stop = True;
            sleep_cond.broadcast();
            return;
        }

        if (hc.isOpen()) {
            disconnectUnlocked();
        } else if (tid && tid != gettid()) {
            # Event thread still running (typical for conn_mgr streaming clients
            # whose legacy msock was never connected) — stop it deterministically.
            stop = True;
            # wake up any sleeping threads
            sleep_cond.broadcast();
            # wait for the event thread to terminate
            waitTidCleared(tid);
        }
    }

    #! Removes any warning @ref Qore::Thread::Queue "Queue" object from the Socket
    /** @par Example:
        @code{.py}
sse.clearWarningQueue();
        @endcode

        @see ServerSentEventClient::setWarningQueue()

        @since %ServerSentEventClient 1.1
    */
    clearWarningQueue() {
        hc.clearWarningQueue();
    }

    #! Sets a @ref Qore::Thread::Queue "Queue" object to receive socket warnings
    /** @par Example:
        @code{.py}
sse.setWarningQueue(5000, 5000, queue, "socket-1");
        @endcode

        @param warning_ms the threshold in milliseconds for individual socket actions (send, receive, connect), if
        exceeded, a socket warning is placed on the warning queue with the following keys:
        - \c "type": a string with the constant value \c "SOCKET-OPERATION-WARNING"
        - \c "operation": a string giving the operation that caused the warning (ex: \c "connect")
        - \c "us": an integer giving the number of microseconds for the operation
        - \c "timeout": an integer giving the warning threshold in microseconds
        - \c "arg": if any \c "arg" argument is passed to the
          @ref setWarningQueue() "ServerSentEventClient::setWarningQueue()" method, it will be included in the warning hash
          here
        @param warning_bs value in bytes per second; if any call has performance below this threshold, a socket
        warning is placed on the warning queue with the following keys:
        - \c "type": a string with the constant value \c "SOCKET-THROUGHPUT-WARNING"
        - \c "dir": either \c "send" or \c "recv" depending on the direction of the data flow
        - \c "bytes": the amount of bytes sent
        - \c "us": an integer giving the number of microseconds for the operation
        - \c "bytes_sec": a float giving the transfer speed in bytes per second
        - \c "threshold": an integer giving the warning threshold in bytes per second
        - \c "arg": if any \c "arg" argument is passed to the
          @ref setWarningQueue() "ServerSentEventClient::setWarningQueue()" method, it will be included in the warning hash
          here
        @param queue the @ref Qore::Thread::Queue "Queue" object to receive warning events
        @param arg an optional argument to be placed in the \c "arg" key in each warning hash (could be used to
        identify the socket for example)
        @param min_ms the minimum transfer time with a resolution of milliseconds for a transfer to be eligible for
        triggering a warning; transfers that take less than this period of time are not eligible for raising a warning

        @throw QUEUE-ERROR the Queue passed has a maximum size set
        @throw SOCKET-SETWARNINGQUEUE-ERROR at least one of \a warning_ms and \a warning_bs must be > 0

        @see ServerSentEventClient::clearWarningQueue()

        @since %ServerSentEventClient 1.1
    */
    setWarningQueue(int warning_ms, int warning_bs, Queue queue, auto arg, timeout min_ms = 1s) {
        hc.setWarningQueue(warning_ms, warning_bs, queue, arg, min_ms);
    }

    #! Returns performance statistics for the socket
    /** @par Example:
        @code{.py}
hash<auto> h = sse.getUsageInfo();
        @endcode

        @return a hash with the following keys:
        - \c "bytes_sent": an integer giving the total amount of bytes sent
        - \c "bytes_recv": an integer giving the total amount of bytes received
        - \c "us_sent": an integer giving the total number of microseconds spent sending data
        - \c "us_recv": an integer giving the total number of microseconds spent receiving data
        - \c "arg": (only if warning values have been set with
          @ref setWarningQueue() "ServerSentEventClient::setWarningQueue()") the optional argument for warning hashes
        - \c "timeout": (only if warning values have been set with
          @ref setWarningQueue() "ServerSentEventClient::setWarningQueue()") the warning timeout in microseconds
        - \c "min_throughput": (only if warning values have been set with
          @ref setWarningQueue() "ServerSentEventClient::setWarningQueue()") the minimum warning throughput in bytes/sec

        @since %ServerSentEventClient 1.1

        @see ServerSentEventClient::clearStats()
    */
    hash<auto> getUsageInfo() {
        return hc.getUsageInfo();
    }

    #! Clears performance statistics
    /** @par Example:
        @code{.py}
sse.clearStats();
        @endcode

        @since %ServerSentEventClient 1.1

        @see ServerSentEventClient::getUsageInfo()
    */
    clearStats() {
        hc.clearStats();
    }

    #! Sets a @ref Qore::Thread::Queue "Queue" object to receive @ref socket_events "socket events"
    /** @par Example:
        @code{.py}
sse.setEventQueue(queue);
        @endcode

        @param queue the @ref Qore::Thread::Queue "Queue" object to receive @ref socket_events "socket events"; note that
        the Queue passed cannot have any maximum size set or a QUEUE-ERROR will be thrown
        @param arg an argument that will be included in each event hash in the \a arg key
        @param with_data if @ref True, then the actual raw data transferred / received is also included in the events

        @throw QUEUE-ERROR the Queue passed has a maximum size set

        @see @ref event_handling for more information

        @since %ServerSentEventClient 1.0
    */
    setEventQueue(Qore::Thread::Queue queue, auto arg, *bool with_data) {
        hc.setEventQueue(queue, arg, with_data);
    }

    #! Removes any @ref Qore::Thread::Queue "Queue" object so that @ref socket_events "socket events" are no longer added to the @ref Qore::Thread::Queue "Queue"
    /** @par Example:
        @code{.py}
sse.setEventQueue();
        @endcode

        @see @ref event_handling for more information

        @since %ServerSentEventClient 1.0
    */
    setEventQueue() {
        hc.setEventQueue();
    }

    # module-local helper: set_exception_chain() must run in the Program whose on_error handles the exception
    private static setMaskedChain(*hash<auto> next) {
        bool chained;
        try {
            if (next) {
                set_exception_chain(next);
            } else {
                set_exception_chain();
            }
            chained = True;
        } catch () {
        }
        if (!chained) {
            set_exception_chain();
        }
    }

    #! Common constructor code
    private constructorInit(hash<auto> opts) {
        thread_end = new SseClientThreadEnd(m, tid_cond);
        saved_opts = opts;
        if (parse_boolean(opts.reconnect)) {
            reconnect = True;
        }
        # set logger, if any
        logger = opts.logger;

        configureAsyncApiOptions(opts);

        if (exists opts.last_event_id) {
            if (!opts.last_event_id.strp()) {
                raiseError("ServerSentEventClient::constructor() options have an invalid 'last_event_id' key with type "
                    "%y; must be a type convertible to a string for the header value in the connection request to the "
                    "SSE server", opts.last_event_id.fullType());
            }
            last_event_id = opts.last_event_id.toString();
        }

        # += to keep "http_opts" "hash<auto>"
        hash<auto> http_opts += opts;
        url = getString(opts, "url", True);

        # remove SSE-only options
        remove http_opts{"logger", "last_event_id", "data", "reconnect", "yield", "start_thread",
            "method", "body", "asyncapi", "asyncapi_channel", "validator",
            "sensitive_headers", "redacted_headers", "redacted_value_headers"};

        if (exists opts.sensitive_headers) {
            sensitive_headers = RestClient::RestDiagnostics::normalizeHeaderNames(opts.sensitive_headers);
        }
        if (exists opts.redacted_headers) {
            redacted_headers = RestClient::RestDiagnostics::normalizeHeaderNames(opts.redacted_headers);
        }
        if (exists opts.redacted_value_headers) {
            redacted_value_headers = RestClient::RestDiagnostics::normalizeHeaderNames(opts.redacted_value_headers);
        }

        if (opts.hasKey("yield")) {
            if (!opts.yield.callp()) {
                raiseError("ServerSentEventClient::constructor() options have an invalid 'yield' key with type "
                    "%y; must be a callable value", opts.yield.fullType());
            }
            yield = opts.yield;
        }

        if (exists opts.start_thread) {
            if (!opts.start_thread.callp()) {
                raiseError("option hash to ServerSentEventClient::constructor() has an invalid 'start_thread' key "
                    "with type %y; must be a callable value", opts.start_thread.fullType());
            }
            start_thread = remove opts.start_thread;
        } else if (*code cap = get_thread_capability("start_thread")) {
            # the capability of the code that the host runs (qorus#867)
            start_thread = cap;
        }
        # the host's registration of producers, if any, as for the start_thread capability (qore#8815)
        close_ctl = new ProducerClose::ProducerCloseControl();

        # set serialization option, if any
        serialization = getString(opts, "data", True, DataSerializationSupport.firstKey());
        if (!DataSerializationSupport{serialization}) {
            unsupportedSerialization();
        }

        # set HTTP method option, if any
        if (opts.hasKey("method")) {
            method = getString(opts, "method").upr();
            if (!method.val()) {
                raiseError("ServerSentEventClient::constructor() options have an empty 'method' value");
            }
        }

        # set request body option, if any
        if (exists opts.body) {
            if (method == "GET") {
                raiseError("ServerSentEventClient::constructor() 'body' option cannot be used with "
                    "GET method");
            }
            request_body = opts.body;
        }

        hash<UrlInfo> uh = parse_url(http_opts.url);
        if (uh.protocol) {
            hash<auto> sh = getSchemes();
            *hash<auto> ph = sh{uh.protocol};
            if (!ph) {
                # the scheme is given only if it is one: it can hold the password of a URL without one (qore#8912)
                raiseError("schema %y is unknown in %y; known schemes: %y", get_masked_url_scheme(uh.protocol),
                    http_mask_url(get_masked_url(http_opts.url)), keys sh);
            }
            # replace sse scheme with an http scheme
            splice http_opts.url, 0, uh.protocol.size(), "http" + (ph.ssl ? "s" : "");
        }

        # ensure that the timeout value is set correctly and consistently
        if (http_opts."timeout") {
            timeout_ms = http_opts."timeout";
        } else {
            http_opts."timeout" = timeout_ms;
        }
        # remove the "token" option and use it if the Authorization header is not set
        if ((*string token = remove http_opts.token) && !http_opts.headers.Authorization) {
            # the header is set in an "auto!" local: a caller's headers option may be narrowed (e.g.
            # hash<string, int> for {"X-Count": 1}), and adding the Authorization header would throw
            hash<auto!> hdr = http_opts.headers ?? {};
            hdr.Authorization = sprintf("%s %s", http_opts.token_type ?? "Bearer", token);
            http_opts.headers = hdr;
        }
        # unconditionally remove any "token_type" option
        remove http_opts.token_type;

        # the request accepts an event stream (WHATWG HTML, "Accept: text/event-stream"), unless the headers option
        # gives an Accept header of its own: a server can refuse a request that does not accept one (qore#9583)
        if (!ServerSentEventClient::hasHeader(http_opts.headers, "accept")) {
            # set in an "auto!" local: a caller's headers option may be narrowed (e.g. hash<string, int>)
            hash<auto!> hdr = http_opts.headers ?? {};
            hdr.Accept = MimeTypeSse;
            http_opts.headers = hdr;
        }

        hc = new HTTPClient(HttpConnection::getTlsFileOptions(http_opts));
        if (sensitive_headers) {
            hc.addSensitiveHeaders(keys sensitive_headers);
        }
    }

    #! Returns the lower-case names of the headers declared with the \c redacted_headers option
    /** @since ServerSentEventClient 1.3
    */
    list<string> getRedactedHeaders() {
        return keys redacted_headers;
    }

    #! Returns the lower-case names of the headers declared with the \c redacted_value_headers option
    /** @since ServerSentEventClient 1.3
    */
    list<string> getRedactedValueHeaders() {
        return keys redacted_value_headers;
    }

    #! Returns the lower-case names of all headers redacted in logged request headers
    private hash<string, bool> getRequestHeaderSet() {
        hash<string, bool> rv = sensitive_headers;
        if (redacted_headers) {
            rv += redacted_headers;
        }
        if (redacted_value_headers) {
            rv += redacted_value_headers;
        }
        return rv;
    }

    private disconnectUnlocked() {
        # disconnect only if possible; in case this method is called from the destructor from the event thread, we
        # cannot wait for the event thread to terminate, as there would be a deadlock
        if (tid && (tid != gettid())) {
            stop = True;
            # wake up any sleeping threads
            sleep_cond.broadcast();
            if (hc.isOpen()) {
                disconnectQuiet();
            }
            # wait for the event thread to terminate
            waitTidCleared(tid);
            cid = -1;
        } else if (!tid) {
            # If the event thread already exited and cleared tid (or never started), still close
            # any open connection on hc so disconnect() never leaves the peer socket open (qore#9118).
            if (hc.isOpen()) {
                disconnectQuiet();
            }
            cid = -1;
        }
    }

    #! Handles messages
    private int handleEvent(hash<SseMessageInfo> event) {
        # the event is not raised once the run is closing (qore#8815)
        *ProducerClose::ProducerCloseRun run = close_run;
        if (run && !run.enter()) {
            return SSEEDC_BREAK;
        }
        on_exit if (run) {
            run.leave();
        }
        try {
            if (event."data".val()) {
                event."data" = deserializeData(event."data");
            }
            if (event.id =~ /^[0-9]+$/) {
                event.id = event.id.toInt();
            }
            validateIncomingEvent(event);
        } catch (hash<ExceptionInfo> ex) {
            logError("Error processing SSE event: %s (event data: %y)", http_get_masked_exception_string(ex),
                http_get_masked_excerpt(event));
            return SSEEDC_CONTINUE;
        }

        notifyObservers(EVENT_SSE_DATA, event);

        return SSEEDC_CONTINUE;
    }

    #! Deserializes data received
    private auto deserializeData(string buf) {
        switch (serialization) {
            case "json":
                return parse_json(buf, json_peer_parse_options());
            case "none":
                return buf;
        }
        unsupportedSerialization();
    }

    private configureAsyncApiOptions(hash<auto> opts) {
        *string asyncapi_url;
        if (exists opts.validator) {
            if (!(opts.validator instanceof AsyncApi::AsyncApi3Schema)) {
                raiseError("ServerSentEventClient::constructor() option 'validator' has type %y; expecting "
                    "AsyncApi::AsyncApi3Schema", opts.validator.fullType());
            }
            asyncapi_validator = opts.validator;
        }
        if (exists opts.asyncapi) {
            if (opts.asyncapi.typeCode() != NT_STRING || !opts.asyncapi.val()) {
                raiseError("ServerSentEventClient::constructor() option 'asyncapi' has type %y and value %y; "
                    "expecting a non-empty string URL or file path", opts.asyncapi.fullType(), opts.asyncapi);
            }
            asyncapi_url = opts.asyncapi;
        }
        if (exists opts.asyncapi_channel) {
            if (opts.asyncapi_channel.typeCode() != NT_STRING || !opts.asyncapi_channel.val()) {
                raiseError("ServerSentEventClient::constructor() option 'asyncapi_channel' has type %y and value %y; "
                    "expecting a non-empty string channel name", opts.asyncapi_channel.fullType(),
                    opts.asyncapi_channel);
            }
            asyncapi_channel = opts.asyncapi_channel;
        }
        if (!asyncapi_validator && asyncapi_url) {
            asyncapi_validator = EnvReferenceProof::readGranted(asyncapi_url, auto sub (string location) {
                return AsyncApi::AsyncApi3Loader::fromUrl(location);
            });
        }
        if (asyncapi_validator && !asyncapi_channel) {
            raiseError("ServerSentEventClient::constructor() option 'asyncapi_channel' is required when 'asyncapi' "
                "or 'validator' is configured");
        }
        if (!asyncapi_validator && asyncapi_channel) {
            raiseError("ServerSentEventClient::constructor() option 'asyncapi_channel' requires 'asyncapi' or "
                "'validator'");
        }
    }

    private validateIncomingEvent(hash<auto> event) {
        if (asyncapi_validator && asyncapi_channel) {
            auto payload = exists event.data ? event.data : NOTHING;
            asyncapi_validator.validateClientIncomingMessage(asyncapi_channel, \payload, getAsyncApiHeaders(event));
            if (exists event.data) {
                event.data = payload;
            }
        }
    }

    private static hash<auto> getAsyncApiHeaders(hash<auto> event) {
        # an event with none of these fields has an empty header hash
        hash<auto> headers = {};
        foreach string key in (("event", "id", "retry", "comment")) {
            if (exists event{key}) {
                headers{key} = event{key};
            }
        }
        return headers;
    }

    #! Throws an UNSUPPORTED-SERIALIZATION error
    private unsupportedSerialization() {
        throw "UNSUPPORTED-SERIALIZATION", sprintf("unsupported data serialization value %y; known serialization "
            "values: %y", serialization, keys DataSerializationSupport);
    }

    #! Called when the connection is closed
    private closingConnection() {
        notifyObservers(EVENT_SSE_CLOSED, {});
    }

    private updateTid(int tid) {
        thread_end.threadStarted(tid);
        self.tid = tid;
    }

    #! Clears the tid and stop variables and wakes up any waiting threads
    private clearTid() {
        remove tid;
        stop = False;
        do_reconnect = False;
        if (tid_waiting) {
            tid_cond.broadcast();
        }
    }

    #! Wait for the event thread with @a old_tid to exit (clear its tid slot).
    /** The previous loop condition <tt>tid && tid != old_tid</tt> exited
        immediately when @c tid was still equal to @a old_tid — i.e. in the
        common case where the event thread had not yet reached its @c on_exit
        block.  That made the caller (@ref disconnectUnlocked /
        @ref disconnectIntern) return while the event thread was still
        running, so callers couldn't rely on "disconnect means the thread
        has stopped".  The correct loop waits WHILE @c tid is still
        @a old_tid, and exits once the event thread clears or replaces it.
    */
    private waitTidCleared(int old_tid) {
        while (tid == old_tid) {
            # the thread ended without calling this object, which is being destroyed: its state is cleared here
            if (thread_end.takeEnded(old_tid)) {
                clearTid();
                break;
            }
            ++tid_waiting;
            tid_cond.wait(m);
            --tid_waiting;
        }
    }

    #! Closes the client if its event thread ended without calling it, also when it was cancelled (qore#9683)
    /** Nothing reads the stream then; must be called with \c m held
    */
    private:internal clearEndedThreadUnlocked() {
        if (tid && thread_end.takeEnded(tid)) {
            clearTid();
            disconnectQuiet();
            cid = -1;
        }
    }

    #! Runs one iteration of the event loop body.
    /** @param state the run state of the event thread's run (qore#8815)

        @return @c 0 to continue, non-zero to break out of the loop

        Extracted so that @ref runEventLoop can drive the loop while
        holding only a WEAK reference to this client — each call to
        @c eventLoopOnce briefly re-strengthens @c self for the
        method-invocation duration (~50 ms maximum, the
        @c isDataAvailable poll), then returns, allowing the destructor
        to fire between iterations.
    */
    private int eventLoopOnce(SseClientRunState state) {
        if (stop || state.stop) {
            logInfo("SSE I/O thread stopping on user request");
            return 1;
        }
        if (do_reconnect) {
            logInfo("SSE I/O thread for an externally-initiated reconnect");
            return 1;
        }

        # test hook (a debug build of the library only; see dbgSetReadHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_read_hook) {
            call_function(dbg_read_hook, "before-wait");
        }
        if (!hc.isDataAvailable(50ms)) {
            yield ? yield() : Qore::thread_yield();
            return 0;
        }
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_read_hook) {
            call_function(dbg_read_hook, "before-read");
        }
        # the client decodes the stream, including chunked transfer encoding and the content encoding, keeping the
        # decoding state between events, and limits the size of an event
        *hash<SseMessageInfo> h = hc.readServerSentEvent(content_encoding, timeout_ms);
        if (!h) {
            logInfo("Server closed the stream");
            return 1;
        }
        # test hook (a debug build of the library only): between the read of an event and its delivery (see
        # dbgSetEventHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_event_hook) {
            call_function(dbg_event_hook);
        }
        int disp = handleEvent(h);
        if (disp == SSEEDC_CONTINUE) {
            return 0;
        } else if (disp == SSEEDC_BREAK) {
            logInfo("I/O thread stopping on request");
            return 1;
        }
        return 1;
    }

    #! Logs an exception that ended the event loop
    /** A stop or a reconnect that was requested closes the connection while the event thread uses it, so the error is
        expected then, and is logged as information; the request is checked when the message is logged, so that it does
        not matter whether it was made before or after the error (qore#9828)

        @param ex the exception
        @param state the run state of the event thread's run (qore#8815)
    */
    private logLoopError(hash<ExceptionInfo> ex, SseClientRunState state) {
        bool requested;
        {
            AutoLock al(m);
            requested = stop || state.stop || do_reconnect;
        }
        if (requested) {
            logInfo("SSE I/O thread stopping on request; the read of the stream ended with %s",
                log_get_masked_exception_summary(ex));
        } else {
            logError("%s: %s", get_ex_pos(ex), log_get_masked_exception_summary(ex));
        }
    }

    #! Builds a 0-arg callable that drives the event loop with a weak self ref.
    /** Defined as a @c static method so the returned closure has no
        implicit @c self capture (closures inside instance methods
        always capture @c self strongly).  The closure captures only the
        parameters @c w and @c started — neither forms a self-reference
        cycle, and @c w is consumed via @c remove on the closure's first
        and only execution.

        Used by both the @c background and @ref start_thread spawn
        paths in @ref start, so PO_NO_THREAD_CONTROL clients also get
        clean auto-destruction (the legacy strong-self closure pattern
        is gone).

        @since ServerSentEventClient 1.1
    */
    private static code<nothing()> makeEventLoopClosure(SseEventThreadCode start,
            Counter connected, SseClientThreadEnd thread_end, ProducerClose::ProducerCloseRun run,
            SseClientRunState state) {
        return sub () {
            ServerSentEventClient::runEventLoop(start, connected, thread_end, run, state);
        };
    }

    #! Background-thread entry point for the event loop (weak-ref path).
    /** Receives the owning @ref ServerSentEventClient as a strong-ref
        argument, then immediately converts it to a WEAK reference via
        @c remove + <tt>:=</tt> and signals @c started.dec().  The background
        thread thereafter holds only a weak ref, so the destructor can
        fire as soon as all external strong refs drop.

        The loop calls @ref eventLoopOnce on the weak ref each
        iteration; each call briefly re-strengthens @c self for the
        method-invocation duration (~50 ms maximum), then returns —
        between iterations the destructor is free to run.  When the
        client is destroyed, the next iteration throws
        @c OBJECT-ALREADY-DELETED, which this wrapper catches and exits
        cleanly.

        @param client0 strong-ref argument carrying the owning client;
            converted to a weak ref on the first line of this method.
            Passing as a parameter avoids a closure capture, which
            would keep the client alive for the full lifetime of the
            background thread.
        @param started signaled (via @c dec) once the strong→weak
            conversion is complete, so the caller's @c start method
            knows it is safe to return — without this, the caller could
            return and drop its own strong ref before the background
            thread has performed the conversion, leaving the spawn
            machinery's transient ref as the only one alive.

        @param connected gates event delivery until the connected notification has been sent
        @param run the run of the producer close contract that the thread belongs to (qore#8815)

        @since ServerSentEventClient 1.1
    */
    private static runEventLoop(SseEventThreadCode start, Counter connected,
            SseClientThreadEnd thread_end, ProducerClose::ProducerCloseRun run, SseClientRunState state) {
        *ServerSentEventClient client0 = start.take();
        if (!client0) {
            # the start_thread code has run the code before
            return;
        }
        # the thread is a thread of its run until it ends; a reconnect thread that it starts is counted before
        on_exit run.threadEnded();
        # the end of the thread is reported on every exit path, after the last call of the client has returned: a
        # disconnect() that waits for the thread returns then (qore#9683)
        on_exit {
            thread_end.threadEnded();
            # test hook (a debug build of the library only): the end has been reported, the thread still runs (see
            # dbgSetThreadEndHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_thread_end_hook) {
                call_function(dbg_thread_end_hook);
            }
        }
        ServerSentEventClient client;
        {
            # before the ends above, which need the lock that connect() holds, also if the thread was cancelled
            on_exit start.released();
            client := remove client0;
        }
        run.threadRunning();
        # Background thread now holds only a weak reference; signal the
        # caller that it is safe to return from start().
        # the stream's events follow the connected event
        connected.waitForZero();

        # Main loop — each iteration is a short instance method call
        # that lets the destructor fire between iterations.
        bool done = False;
        while (!done) {
            # test hook (a debug build of the library only): the thread holds the client only by its weak reference
            # here (see dbgSetLoopHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_loop_hook) {
                call_function(dbg_loop_hook);
            }
            if (!client) {
                return;
            }
            int rv;
            try {
                rv = client.eventLoopOnce(state);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    # the client is being destroyed, and its destructor waits for this thread
                    return;
                }
                # test hook (a debug build of the library only; see dbgSetReadHook())
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_read_hook) {
                    call_function(dbg_read_hook, "error-raised");
                }
                # Any other exception: log if possible, then exit.
                try {
                    if (client) {
                        client.logLoopError(ex, state);
                    }
                } catch (hash<ExceptionInfo> ex2) {
                    if (ex2.err == "OBJECT-ALREADY-DELETED") {
                        return;
                    }
                }
                done = True;
            }
            if (!done && rv != 0) {
                done = True;
            }
        }

        # Cleanup phase — also via the weak ref so a destroy mid-shutdown
        # doesn't crash.  Each call may re-strengthen briefly.  This
        # subsumes the earlier `if (!self) return;` issue #4697 guard:
        # the OBJECT-ALREADY-DELETED catch below covers the same race
        # without needing a manual `self`-liveness check (which would
        # also need the weak-ref invocation pattern to be safe).
        try {
            if (client) {
                client.eventLoopShutdown(run, state);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED") {
                return;
            }
            rethrow;
        }
    }

    #! Cleanup invoked after the event loop exits (weak-ref path).
    /** Performs post-loop cleanup: closingConnection, socket shutdown, clearTid, and optional reconnect.
        Called from
        @ref runEventLoop via the weak ref, so it briefly re-strengthens
        @c self for the method-invocation duration only.

        @param run the run of the producer close contract that the event thread belongs to (qore#8815)
        @param state the run state of that run (qore#8815)
    */
    private eventLoopShutdown(ProducerClose::ProducerCloseRun run, SseClientRunState state) {
        closingConnection();

        if (hc.isOpen()) {
            # HTTPClient::isOpen() tracks its connection manager as well as its raw socket;
            # Socket::shutdown()/close() only touch the raw socket and leave the manager-backed
            # SSE connection open on the peer until the client is destroyed (qore#9118).
            disconnectQuiet();
        }

        bool stopped;
        bool do_reconn;
        {
            m.lock();
            on_exit m.unlock();
            stopped = stop || state.stop || run != close_run;
            do_reconn = reconnect && !stopped;
            clearTid();
            # this call holds a reference to the client: disconnect() waits until it has returned (qore#9683)
            thread_end.startRelease();
        }
        logDebug("SSE I/O thread with TID %d terminating", gettid());

        if (do_reconn) {
            # test hook (a debug build of the library only): between clearTid() and startReconnect() (see
            # dbgSetConnectHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connect_hook) {
                call_function(dbg_connect_hook, "before-start-reconnect");
            }
            startReconnect(run, state);
        } else {
            if (stopped) {
                logInfo("Disconnected sse connection on external request");
            } else {
                logInfo("Disconnected sse connection; reconnect flag not set");
            }
        }
    }

    #! Starts a reconnect
    /** Uses the same weak-self spawn pattern as @ref start "start": a static
        closure factory whose returned callable holds @c self only via
        the captured @c w parameter, which the closure body consumes via
        @c remove on first execution.  The reconnect thread therefore
        does not keep this client alive on its own.

        @param run the run of the producer close contract that the reconnect thread belongs to (qore#8815)
        @param state the run state of that run (qore#8815)
    */
    private startReconnect(ProducerClose::ProducerCloseRun run, SseClientRunState state) {
        # the reconnect thread is a thread of its own run, counted before it is started, so that the run does not
        # complete between the end of the event thread and the reconnect, and an ending event thread of a replaced run
        # never spawns a reconnect thread in a newer run (qore#8815)
        # the reconnect thread holds the client from its start: disconnect() waits until it has released it; recorded
        # under the lock of the check, so that a disconnect() that closed the run finds the record or no thread is
        # started (qore#9683)
        *string end_key;
        {
            AutoLock al(m);
            if (!state.stop && run == close_run && run.threadStarted()) {
                end_key = thread_end.reconnectStarting();
            }
        }
        if (!exists end_key) {
            logInfo("Disconnected sse connection; the client was closed: no reconnect");
            return;
        }
        SseReconnectThread thread(self, run, state, thread_end, end_key);
        code<nothing()> fn = ServerSentEventClient::makeReconnectClosure(thread);
        int tid;
        try {
            tid = start_thread ? start_thread(fn) : background fn();
        } catch (hash<ExceptionInfo> ex) {
            thread.abandon();
            rethrow;
        }
        thread_end.reconnectStarted(end_key);
        logInfo("Disconnected sse connection; starting reconnect in TID %d", tid);
    }

    #! Builds a 0-arg callable that drives a reconnect with a weak self ref.
    /** Counterpart to @ref makeEventLoopClosure for the reconnect path.
        Same rationale: static method = no implicit @c self capture, the
        closure consumes @c w via @c remove on first execution.

        @since ServerSentEventClient 1.1
    */
    private static code<nothing()> makeReconnectClosure(SseReconnectThread thread) {
        return sub () {
            ServerSentEventClient::runReconnect(thread);
        };
    }

    #! Background-thread entry point for the reconnect loop (weak-ref path).
    /** Mirrors @ref runEventLoop "runEventLoop": receives @c client0 as a strong-ref
        argument, immediately converts it to a weak ref via @c remove +
        <tt>:=</tt>, then drives the reconnect via short instance-method
        invocations so the destructor can fire between iterations.

        @since ServerSentEventClient 1.1
    */
    private static runReconnect(SseReconnectThread thread) {
        # the thread is a thread of its run until it ends; the event thread of the new connection is counted before;
        # reported on every exit path, after the last call of the client has returned (qore#9683)
        on_exit thread.ended();
        *ServerSentEventClient client0 = thread.take();
        if (!client0) {
            # the start of the thread failed, or the start_thread code has run the code before
            return;
        }
        ServerSentEventClient client := remove client0;
        try {
            if (client) {
                client.doReconnectInRun(thread.run, thread.state);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED") {
                return;
            }
            rethrow;
        }
    }

    #! Makes the reconnect of a reconnect thread in the thread's own run (qore#8815)
    /** The thread's run and state are recorded for the thread, so that the reconnect stops when its run is closing or
        a connect() has replaced it, and never connects in another run
    */
    private:internal doReconnectInRun(ProducerClose::ProducerCloseRun run, SseClientRunState state) {
        {
            AutoLock al(m);
            reconnect_runs{gettid()} = (run, state);
        }
        on_exit defer_thread_cancel(sub () {
            AutoLock al(m);
            remove reconnect_runs{gettid()};
        });
        doReconnect();
    }

    #! Returns True if the run of the calling reconnect thread is closing or has been replaced; m is held
    private bool reconnectRunStoppedUnlocked() {
        *list<auto> rr = reconnect_runs{gettid()};
        if (!rr) {
            return run_state.stop;
        }
        SseClientRunState state = rr[1];
        return state.stop || rr[0] != close_run;
    }

    #! Returns True if the run of the calling reconnect thread is closing or has been replaced
    private bool reconnectRunStopped() {
        AutoLock al(m);
        return reconnectRunStoppedUnlocked();
    }

    #! Handles reconnections
    private doReconnect() {
        try {
            if (reconnectRunStopped()) {
                logInfo("Reconnect: the client was closed or connected again; no reconnect");
                return;
            }
            # test hook (a debug build of the library only): before reconnectPreamble() (see dbgSetConnectHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connect_hook) {
                call_function(dbg_connect_hook, "reconnect-preamble");
            }
            reconnectPreamble();

            # connect to the new gateway
            int retries = 0;
            while (!stop && !reconnectRunStopped()) {
                # test hook (a debug build of the library only): before each attempt (see dbgSetReconnectHook())
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_reconnect_hook) {
                    call_function(dbg_reconnect_hook);
                }
                hash<auto> info;
                try {
                    reestablishConnection(\info);
                    break;
                } catch (hash<ExceptionInfo> ex) {
                    ++retries;
                    if (MaxReconnectRetries > 0 && (retries == MaxReconnectRetries)) {
                        logError("Reconnect %d: failed (%s); max retries exhausted", retries,
                            log_get_masked_exception_summary(ex));
                        rethrow;
                    }
                    logInfo("Reconnect %d: failed to connect to ServerSentEvent server: %s; sleeping for %y and "
                        "retrying", retries, log_get_masked_exception_summary(ex), ReconnectDelay);

                    # Use the Mutex and Condition variable to delay, because sleep() is protected with
                    # PO_NO_PROCESS_CONTROL
                    AutoLock al(m);
                    # the close request made before the wait is not lost (qore#8815)
                    if (!stop && !reconnectRunStoppedUnlocked()) {
                        sleep_cond.wait(m, ReconnectDelay);
                    }
                }
            }
            if (stop || reconnectRunStopped()) {
                logInfo("Reconnect %d: interrupted by disconnect request", retries);
            }

            reconnectPostamble();
        } catch (hash<ExceptionInfo> ex) {
            try {
                logError("Failed to reconnect: %s", http_get_masked_exception_string(ex));
            } catch (hash<ExceptionInfo> ex0) {
                if (ex0.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
    }

    #! Executes before a reconnect
    private reconnectPreamble() {
        # disconnect if still connected; check and disconnect under one lock so a new run's connection is not
        # closed (qore#8815 B5)
        {
            AutoLock al(m);
            if (reconnectRunStoppedUnlocked()) {
                return;
            }
            disconnectInternUnlocked();
        }
        # log connect with URL
        string sseurl = hc.getSafeURL();
        sseurl =~ s/^http/sse/;
        # the query of the URL can hold a credential (qore#9192)
        logInfo("Reconnect to %y", http_mask_url(sseurl));
    }

    #! Connects to the server when reconnecting
    private reestablishConnection(reference<hash<auto>> info) {
        connectIntern(NOTHING, \info, True);
    }

    #! Executes after a reconnect
    private reconnectPostamble() {
        # intentionally empty
    }

    private logArgs(LoggerLevel level, string message, *softlist<auto> args) {
        try {
            LoggerWrapper::logArgs(level, sprintf("ServerSentEventClient %s: ", cid) + message, args);
        } catch (hash<ExceptionInfo> ex) {
            if (SandboxManager::isTerminalIoAllowed()) {
                stderr.printf("ServerSentEventClient cannot log: %s: %s msg: %s",
                    log_get_masked_exception_summary(ex), level.getStr(),
                    vsprintf(message, args));
            }
        }
    }

    private logDebug(string fmt, ...) {
        logArgs(LoggerLevel::DEBUG, fmt, argv);
    }

    private logInfo(string fmt, ...) {
        logArgs(LoggerLevel::INFO, fmt, argv);
    }

    private logWarn(string fmt, ...) {
        logArgs(LoggerLevel::WARN, fmt, argv);
    }

    #! Returns @ref True if a hash of headers has a header with the given lower-case name, compared without regard to case
    private static bool hasHeader(*hash<auto> hdr, string lname) {
        foreach string k in (keys hdr) {
            if (k.lwr() == lname) {
                return True;
            }
        }
        return False;
    }

    #! Returns the request information of a failed connection for the log and the exception (qore#9192)
    /** The request target, the effective URL and the URLs of followed redirects are masked as URLs, so that every
        query value is masked; the rest is masked with http_mask_value()
    */
    private static auto maskConnectInfo(auto info) {
        if (info.typeCode() != NT_HASH) {
            return http_mask_value(info);
        }
        # a new hash<auto> ({} + ...): a copy keeps the type of the caller's hash (ex: hash<string, int>), which a
        # masked value may not have, and the result goes into the log and the exception of the failed connection
        hash<auto> rv = {} + info;
        foreach string k in (keys rv) {
            if (rv{k}.typeCode() == NT_STRING) {
                if (k == "request-uri") {
                    rv{k} = http_mask_url(rv{k});
                } else if (k == "effective-url" || k =~ /^redirect-[0-9]+$/) {
                    rv{k} = http_mask_url(get_masked_url(rv{k}));
                }
            }
        }
        # the Host header of the request gives the host of the URL, which can hold credentials (qore#9640)
        if (rv.hasKey("headers")) {
            rv.headers = http_mask_host_headers(rv.headers);
        }
        if (rv.redirects.typeCode() == NT_LIST) {
            rv.redirects = map ServerSentEventClient::maskRedirect($1), rv.redirects;
        }
        return http_mask_value(rv);
    }

    #! Returns a followed redirect of the request information with its URLs masked (qore#9192, qore#8885)
    private static auto maskRedirect(auto r) {
        if (r.typeCode() != NT_HASH) {
            return r;
        }
        # a new hash<auto> ({} + ...): a copy keeps the type of the caller's hash (ex: hash<string, int>), which a
        # masked value may not have, and the result goes into the log and the exception of the failed connection
        hash<auto> rv = {} + r;
        foreach string k in ("request_url", "target_url", "location") {
            if (rv{k}.typeCode() == NT_STRING) {
                rv{k} = http_mask_url(get_masked_url(rv{k}));
            }
        }
        if (rv.headers.typeCode() == NT_HASH) {
            hash<auto> hdrs = rv.headers;
            foreach string hk in (keys hdrs) {
                string lhk = hk.lwr();
                if (lhk == "location" || lhk == "content-location") {
                    if (hdrs{hk}.typeCode() == NT_STRING) {
                        hdrs{hk} = http_mask_url(get_masked_url(hdrs{hk}));
                    } else if (hdrs{hk}.typeCode() == NT_LIST) {
                        hdrs{hk} = map $1.typeCode() == NT_STRING ? http_mask_url(get_masked_url($1)) : $1, hdrs{hk};
                    }
                }
            }
            rv.headers = http_mask_host_headers(hdrs);
        }
        return rv;
    }

    private logError(string fmt, ...) {
        logArgs(LoggerLevel::ERROR, fmt, argv);
    }

    #! Performs the HTTP socket connection to the ServerSentEvent server
    private hash<auto> connectUnlocked(*hash<auto> hdr0, string eff_method, *data eff_body,
            *reference<hash<auto>> info, *bool reconnect) {
        # in case hdr0 is hash<string, int> or similar
        hash<auto> hdr = {
            "User-Agent": DefaultUserAgent,
        } + hdr0;
        if (last_event_id) {
            hdr."Last-Event-ID" = last_event_id;
        }

        # serialize body for non-GET methods
        *data send_body;
        if (exists eff_body) {
            if (serialization == "json" && eff_body.typeCode() != NT_STRING) {
                send_body = make_json(eff_body);
            } else {
                send_body = eff_body;
            }
            if (serialization == "json" && !hdr."Content-Type") {
                hdr."Content-Type" = MimeTypeJson;
            }
        }

        hash<auto> rh;
        {
            on_error {
                *hash<auto> req_hdrs = info.headers ?? hdr;
                # the request headers can hold credentials, such as an Authorization header made from the URL
                # or credential-derived header options (qore#9536)
                auto safe_info = MaskingLoggerWrapper::maskHandledValue(info, auto sub (auto i) {
                    hash<string, bool> req_set = getRequestHeaderSet();
                    auto rv = RestClient::RestDiagnostics::redact(i, req_hdrs, sensitive_headers,
                        redacted_value_headers);
                    if (rv.typeCode() == NT_HASH && rv.headers.typeCode() == NT_HASH && req_set) {
                        rv.headers = RestClient::RestDiagnostics::headers(rv.headers, req_set);
                    }
                    return rv;
                });
                # a failure of the log message does not stop the exception, which is raised masked below
                try {
                    logArgs(reconnect ? LoggerLevel::DEBUG : LoggerLevel::ERROR, "error connecting to %s: %Y",
                        (http_mask_url(get_masked_url(url)), maskConnectInfo(safe_info)));
                } catch () {
                    # the message is not logged
                }
                # the argument of the HTTP client's exception can hold the raw response headers and URLs (qore#8885)
                # and echoed credential-derived header values (qore#9536)
                *hash<auto> safe_ex = MaskingLoggerWrapper::maskHandledException($1,
                    auto sub (hash<ExceptionInfo> ex) {
                        hash<auto> rv = RestClient::RestDiagnostics::redact(ex, req_hdrs, sensitive_headers,
                            redacted_value_headers);
                        return rv + {
                            "desc": sprintf("%s: info: %y", http_mask_data(rv.desc),
                                maskConnectInfo(safe_info{"request-uri", "response-uri"})),
                            "arg": maskConnectInfo(rv.arg),
                        };
                    });
                ServerSentEventClient::setMaskedChain(safe_ex.next);
                rethrow safe_ex.err, safe_ex.desc, safe_ex.arg;
            }
            # Use sendAndStream so the response body stays on the connection
            # for incremental reads via readServerSentEvent / readHTTPChunk.
            # A regular send() would return the connection to the conn_mgr pool
            # after the HTTP response, breaking subsequent streaming reads.
            rh = hc.sendAndStream(eff_method, NOTHING, send_body, hdr, \info);
        }

        if (rh.status_code != 200) {
            *hash<auto> req_hdrs = info.headers ?? hdr;
            *string safe_status_msg = exists rh.status_message
                ? http_mask_data(RestClient::RestDiagnostics::redact(rh.status_message, req_hdrs,
                    sensitive_headers, redacted_value_headers))
                : NOTHING;
            raiseError("HTTP server at URL %y returned status code '%d %s' to our request; expecting '200 OK'",
                mask_diagnostic_url(hc.getSafeURL() ?? ""), rh.status_code, safe_status_msg);
        }

        if (rh."content-type" != MimeTypeSse) {
            *hash<auto> req_hdrs = info.headers ?? hdr;
            auto safe_ct = exists rh."content-type"
                ? RestClient::RestDiagnostics::redact(rh."content-type", req_hdrs, sensitive_headers,
                    redacted_value_headers)
                : NOTHING;
            raiseError("HTTP server at URL %y did not return Content-Type: %s; got %y instead", mask_diagnostic_url(hc.getSafeURL() ?? ""),
                MimeTypeSse, safe_ct);
        }
        if (rh.hasKey("content-length")) {
            raiseError("HTTP server at URL %y return Content-Length: %d; invalid server response", mask_diagnostic_url(hc.getSafeURL() ?? ""),
                rh."content-length");
        }
        # the encoding of each connection is set from its response
        # a list field: several lines mean the same as one line with their values joined (RFC 9110 section 5.3)
        *string ce = http_get_list_field(rh, "content-encoding");
        content_encoding = ce ? ce.lwr() : NOTHING;
        switch (content_encoding) {
            case "deflate":
            case "x-deflate":
            case "gzip":
            case "x-gzip":
            case "bzip2":
            case "x-bzip2":
            case "br":
            case "zstd":
            case NOTHING:
            case "identity":
                break;

            default:
                throw "ENCODING-ERROR", sprintf("Don't know how to handle Content-Encoding %y", content_encoding);
        }
        chunked = False;
        if (rh."transfer-encoding".val()) {
            if (rh."transfer-encoding" == "chunked") {
                chunked = True;
            } else {
                raiseError("HTTP server at URL %y returned unsupported Transfer-Encoding: %y", mask_diagnostic_url(hc.getSafeURL() ?? ""),
                    rh."transfer-encoding");
            }
        }

        logInfo("Connected to %y (open: %y content encoding: %y chunked: %y)", http_mask_url(hc.getSafeURL()),
            hc.isOpen(), content_encoding, chunked ?? False);
        ++num_connects;
        cid = seq.next();

        return rh;
    }

    #! throsse an exception due to an error
    private raiseError(string fmt, ...) {
        throw "SSE-ERROR", vsprintf(fmt, argv);
    }
}
}

namespace Priv {
class QueuedObserver inherits DataProvider::Observer {
    private {
        Queue q();
    }

    Queue getQueue() {
        return q;
    }

    #! This method is called when an event is raised
    update(string event_id, hash<auto> data_) {
        q.push(data_."data");
    }
}
}
