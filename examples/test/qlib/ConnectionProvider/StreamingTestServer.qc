# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

#! An HTTP/1.1 server that records its requests and answers each on a connection of its own
/** With a certificate, clients connect to it with TLS.  Include it with %include.
*/
class StreamingTestServer {
    public {
        int port;
    }

    private {
        Socket listener();
        Mutex m();
        Condition cond();
        bool stopping = False;
        #! the requests received: method, path, authorization, proxy_authorization and body
        list<hash<auto>> requests = ();
        #! the open event streams
        list<Socket> streams = ();
        Counter threads();
        #! returns the response of a request: status, headers, body, and hold to keep an event stream open
        code<hash<auto>(hash<auto>)> responder;
        *SSLCertificate cert;
        *SSLPrivateKey key;
    }

    constructor(code<hash<auto>(hash<auto>)> responder, *SSLCertificate cert, *SSLPrivateKey key) {
        self.responder = responder;
        self.cert = cert;
        self.key = key;
        listener.bind("127.0.0.1:0");
        listener.listen();
        port = listener.getSocketInfo().port;
        threads.inc();
        background acceptLoop();
    }

    #! Returns the requests received and forgets them
    list<hash<auto>> takeRequests() {
        AutoLock al(m);
        list<hash<auto>> rv = requests;
        requests = ();
        return rv;
    }

    #! Waits for a request with the given text in its body; any request has an empty text
    bool waitForBody(string text) {
        date end = now_us() + 30s;
        AutoLock al(m);
        while (!(select requests, $1.body.find(text) >= 0)) {
            int left = get_duration_milliseconds(end - now_us());
            if (left <= 0) {
                return False;
            }
            cond.wait(m, left);
        }
        return True;
    }

    #! Sends an event on every open event stream
    sendEvent(string event) {
        AutoLock al(m);
        map $1.send(event, 10s), streams;
    }

    #! Ends every open event stream
    endStreams() {
        AutoLock al(m);
        map $1.shutdown(), streams;
        streams = ();
        cond.broadcast();
    }

    stop() {
        {
            AutoLock al(m);
            stopping = True;
            cond.broadcast();
        }
        endStreams();
        # wakes the accept
        Socket wake();
        wake.connect("127.0.0.1:" + port, 10s);
        threads.waitForZero();
        listener.close();
    }

    private acceptLoop() {
        on_exit threads.dec();
        while (True) {
            Socket sock = listener.accept();
            {
                AutoLock al(m);
                if (stopping) {
                    return;
                }
            }
            threads.inc();
            background serve(sock);
        }
    }

    private serve(Socket sock) {
        on_exit threads.dec();
        try {
            if (cert) {
                sock.setCertificate(cert);
                sock.setPrivateKey(key);
                sock.upgradeServerToSSL(30s);
            }
            hash<auto> hdr = sock.readHTTPHeader(30s);
            string body = "";
            if (hdr."transfer-encoding" == "chunked") {
                body = (sock.readHTTPChunkedBodyBinary(30s).body ?? binary()).toString();
            } else if (hdr."content-length".toInt()) {
                body = sock.recvBinary(hdr."content-length".toInt(), 30s).toString();
            }
            hash<auto> req = {
                "method": hdr.method,
                "path": hdr.path,
                "authorization": hdr.authorization,
                "proxy_authorization": hdr."proxy-authorization",
                "body": body,
            };
            hash<auto> resp = responder(req);
            string text = sprintf("HTTP/1.1 %d X\r\nConnection: close\r\n", resp.status ?? 200);
            map text += sprintf("%s: %s\r\n", $1.key, $1.value), resp.headers.pairIterator();
            if (!resp.hold) {
                text += sprintf("Content-Length: %d\r\n", (resp.body ?? "").size());
            }
            text += "\r\n" + (resp.body ?? "");
            # the request is recorded before the client can get the answer
            AutoLock al(m);
            push requests, req;
            cond.broadcast();
            sock.send(text, 30s);
            if (resp.hold && !stopping) {
                streams += sock;
            }
        } catch (hash<ExceptionInfo> ex) {
            # a client that closes its connection ends its request
        }
    }
}
