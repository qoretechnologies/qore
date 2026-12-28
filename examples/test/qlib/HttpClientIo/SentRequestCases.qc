# -*- mode: qore; indent-tabs-mode: nil -*-

/*  SentRequestCases.qc

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

    qoretechnologies/qore#10254: a request that was given to its protocol can have reached the server, also if the
    submission fails after that, for example because the HTTP/3 connection ends before the stream of the request is
    registered, or because the I/O thread cannot be woken.  Such a request counts as sent: it is sent again only if its
    method is idempotent, with each API of the connection manager and of RestClientIo.  Before, the failed submission
    left the stream handle without a stream ID, so the request was taken for one that was never sent, and a POST could
    reach the server twice.

    The order is fixed without sleeps.  In the "register" cases, the hold point "h3-register" of a debug build of the
    library stops the submitting thread after the request was submitted to the QUIC session and before its stream is
    registered; the test waits until the server has the request, ends the connection, and lets the thread go on.  In the
    "after submit" cases, a hook that runs right after the submit and before the I/O thread is woken waits until the
    server has the request, ends the connection and raises an error, as a failed wake would.  In the "not sent" cases
    the connection ends before the submit: the request is sent again whatever its method.

    This file has the cases of HttpClientSentRequestNotResent.qtest and RestClientIoSentRequest.qtest, which define the
    calls that send the request.
*/

#! Answers every request; the first requests for /sent are reported and held until the test releases them
class SentHandler inherits AbstractHttpRequestHandler {
    public {
        #! The number of requests for /sent
        Counter requests();
        #! Receives True for each held request when it arrived
        Queue held();
        #! Releases a held request
        Queue release();
        #! The number of requests that are held
        int hold_count = 1;
    }

    private {
        Mutex m();
        int held_count = 0;
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        if (TestConnectionCount::foreignTcpRequest(cx)) {
            return <HttpResponseInfo>{"code": 404};
        }
        if (hdr.path =~ /sent$/) {
            requests.inc();
            bool hold;
            {
                AutoLock al(m);
                if (held_count < hold_count) {
                    ++held_count;
                    hold = True;
                }
            }
            if (hold) {
                held.push(True);
                # a bound for a failed test only: the test releases the request once its connection ended
                release.get(60s);
            }
        }
        if (hdr.accept =~ /event-stream/) {
            return makeResponse(200, "data: ok\n\n", {"Content-Type": MimeTypeSse});
        }
        return makeResponse(200, "ok", {"Content-Type": MimeTypeText});
    }
}

#! The cases of a request that is submitted on a connection that ends
class SentRequestCases inherits QUnit::Test {
    private {
        *ServiceTlsPki pki;
        *TmpDir tmp;
        list<TcpOnlyHttpsListenerGuard> udp_guards = ();
    }

    public {
        #! A bound for a failed test only
        const Guard = 30s;

        #! The error that the hook raises
        const HookErrors = {
            "h1": "HTTP1-CONNECTION-CLOSED",
            "h2": "HTTP2-CONNECTION-CLOSED",
            "h3": "HTTP3-PEER-CLOSE",
        };
    }

    constructor(string name, *reference<list<auto>> args) : Test(name, "1.0", \args) {
    }

    #! Adds the cases of the given calls
    private addSentCases(list<string> apis) {
        foreach string api in (apis) {
            foreach string method in ("GET", "POST") {
                foreach bool peer_close in (False, True) {
                    addTestCase(sprintf("h3 %s %s: %s before the stream is registered", api, method,
                        peer_close ? "the peer closed the session" : "the connection was aborted"),
                        \endedBeforeRegister(), (api, method, peer_close));
                }
                foreach string proto in ("h1", "h2", "h3") {
                    addTestCase(sprintf("%s %s %s: an error after the submit", proto, api, method),
                        \failedAfterSubmit(), (proto, api, method));
                    addTestCase(sprintf("%s %s %s: the connection ended before the submit", proto, api, method),
                        \endedBeforeSubmit(), (proto, api, method));
                }
            }
        }
    }

    #! Sends a request for /sent with the given call; returns its error, if any
    abstract private *hash<auto> send(string api, HttpClientConnectionManager mgr, string url, string method);

    #! Returns @ref True if the call reports a failure without the error of the request
    private bool hidesError(string api) {
        return False;
    }

    globalSetUp() {
        if (Option::HAVE_LIBRARY_DEBUGGING && !ServiceTlsPki::unavailable()) {
            tmp = new TmpDir("sent-request-");
            pki = new ServiceTlsPki(tmp.path);
        }
    }

    globalTearDown() {
        delete udp_guards;
        delete pki;
        delete tmp;
    }

    private check() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("the hold points and test hooks need a debug build of the library");
        }
        if (*string why = ServiceTlsPki::unavailable()) {
            testSkip(why);
        }
    }

    private static setAfterSubmitHook(*code hook) {
        call_static_method("HttpClientIo::HttpClientConnection", "dbgSetAfterSubmitHook", hook);
    }

    private static setBeforeSubmitHook(*code hook) {
        call_static_method("HttpClientIo::HttpClientStreamHandle", "dbgSetBeforeSubmitHook", hook);
    }

    private HttpServer startServer(SentHandler handler, string proto, reference<string> url) {
        HttpServer server(<HttpServerOptionInfo>{
            "logger": new Logger("sent-request", LoggerLevel::getLevelError()),
        });
        server.setDefaultHandler("sent", handler);
        hash<HttpListenerOptionInfo> lo = <HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0};
        if (proto == "h1") {
            url = sprintf("http://127.0.0.1:%d", server.addListener(lo).port);
            return server;
        }
        lo.cert = new SSLCertificate(pki.localhost_cert);
        lo.key = new SSLPrivateKey(pki.localhost_key);
        if (proto == "h3") {
            lo.enable_h3 = True;
            url = sprintf("https://127.0.0.1:%d", server.addListener(lo).port);
        } else {
            TcpOnlyHttpsListenerGuard guard(server, lo);
            udp_guards += guard;
            url = sprintf("https://127.0.0.1:%d", guard.port);
        }
        return server;
    }

    private HttpClientConnectionManager getManager(string proto) {
        return new HttpClientConnectionManager(<HttpClientConnectionManagerOptions>{
            "protocol": proto,
            "max_request_retries": 2,
            "ssl_verify_mode": SSL_VERIFY_PEER,
            "ssl_ca_file": pki.ca_file,
        });
    }

    #! Waits until the connection is closed
    private static waitForClosed(HttpClientConnection conn) {
        int cs = conn.getConnectionState();
        while (cs != HttpClientConnectionState::Closed) {
            cs = conn.waitForStateChange(cs, Guard);
        }
    }

    #! Checks the result of a request that reached the server on the connection that ended
    private checkSent(string method, *hash<auto> err, int requests) {
        if (method == "GET") {
            assertEq(NOTHING, err, "the GET request was sent again");
            assertEq(2, requests, "the server received the GET request twice");
        } else {
            assertEq(1, requests, sprintf("the server received the POST request once (%y)", err));
            assertTrue(exists err, "the POST request failed");
            assertNeq("TEST-ERROR", err.err, err.desc);
            assertNeq("HTTPCLIENT-NOT-READY", err.err, err.desc);
        }
    }

    #! The HTTP/3 connection ends after the server received the request and before the client registered its stream
    endedBeforeRegister(string api, string method, bool peer_close) {
        check();
        SentHandler handler();
        string url;
        HttpServer server = startServer(handler, "h3", \url);
        on_exit server.stop();
        on_exit handler.release.push(True);
        HttpClientConnectionManager mgr = getManager("h3");
        on_exit mgr.closeAll();
        assertEq(200, mgr.request(url, "GET", "/warm", NOTHING, NOTHING, Guard).status_code);

        *HttpClientConnection taken;
        setBeforeSubmitHook(sub (HttpClientConnection conn) {
            if (!taken) {
                taken = conn;
            }
        });
        on_exit setBeforeSubmitHook();
        Counter reached(1);
        Counter go_on(1);
        on_exit call_function("dbg_http_hold_clear");
        on_exit if (go_on.getCount()) {
            go_on.dec();
        }
        call_function("dbg_http_hold_at", "h3-register", reached, go_on);

        Queue result();
        background sub () {
            result.push({"err": send(api, mgr, url, method)});
        }();
        assertEq(0, reached.waitForZero(Guard), "the submitting thread is held before the registration");
        assertTrue(handler.held.get(Guard), "the server received the request");
        Http3ClientPollOperation op = cast<Http3ClientPollOperation>(taken.getPollOperation());
        if (peer_close) {
            op.setSubmitError("HTTP3-PEER-CLOSE", "QUIC connection closed by the peer (test)");
        } else {
            op.abort();
        }
        waitForClosed(taken);
        go_on.dec();
        *hash<auto> err = result.get(60s).err;
        checkSent(method, err, handler.requests.getCount());
        if (err && !hidesError(api)) {
            assertEq(peer_close ? "HTTP3-PEER-CLOSE" : "HTTP3-ABORT", err.err, err.desc);
        }
    }

    #! Sets the hook that ends the connection of the first request after its submit and raises an error
    private setFailAfterSubmit(SentHandler handler, string proto) {
        bool done = False;
        setAfterSubmitHook(sub (HttpClientConnection conn) {
            if (done) {
                return;
            }
            done = True;
            conn.notifyPendingData();
            handler.held.get(Guard);
            conn.getPollOperation().abort();
            waitForClosed(conn);
            throw HookErrors{proto}, "the wake failed (test)";
        });
    }

    #! The submission fails after the server received the request
    failedAfterSubmit(string proto, string api, string method) {
        check();
        SentHandler handler();
        string url;
        HttpServer server = startServer(handler, proto, \url);
        on_exit server.stop();
        on_exit handler.release.push(True);
        HttpClientConnectionManager mgr = getManager(proto);
        on_exit mgr.closeAll();
        assertEq(200, mgr.request(url, "GET", "/warm", NOTHING, NOTHING, Guard).status_code);

        setFailAfterSubmit(handler, proto);
        on_exit setAfterSubmitHook();
        *hash<auto> err = send(api, mgr, url, method);
        checkSent(method, err, handler.requests.getCount());
        if (err && !hidesError(api)) {
            assertEq(HookErrors{proto}, err.err, err.desc);
        }
    }

    #! The connection ends before the submit: the request was not sent, and is sent again whatever its method
    endedBeforeSubmit(string proto, string api, string method) {
        check();
        SentHandler handler();
        # nothing is held: the request reaches the server once
        handler.release.push(True);
        string url;
        HttpServer server = startServer(handler, proto, \url);
        on_exit server.stop();
        HttpClientConnectionManager mgr = getManager(proto);
        on_exit mgr.closeAll();
        assertEq(200, mgr.request(url, "GET", "/warm", NOTHING, NOTHING, Guard).status_code);

        bool done = False;
        setBeforeSubmitHook(sub (HttpClientConnection conn) {
            if (!done) {
                done = True;
                conn.getPollOperation().abort();
                waitForClosed(conn);
            }
        });
        on_exit setBeforeSubmitHook();
        *hash<auto> err = send(api, mgr, url, method);
        assertTrue(done, "the first connection ended before the submit");
        assertEq(NOTHING, err, "the request was sent on a new connection");
        assertEq(1, handler.requests.getCount(), "the server received the request once");
    }
}
