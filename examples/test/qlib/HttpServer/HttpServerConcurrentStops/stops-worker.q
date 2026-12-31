#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of the HttpServerConcurrentStops-<n>.qtest tests: stops of a server and of its listeners that run at the
# same time
#   stops-worker.q request <h1|h2|h3> <stop|stopImmediate|stopNoWait|delete|listener> <call>
#       a request of listener A makes the call while the server stops, or while another call stops listener A:
#       "stopListenerID" and "stopListener" stop listener B, "own" stops listener A, "server" stops the server
#   stops-worker.q notification
#       the stop notification of each listener stops the other ones while the server stops
#   stops-worker.q direct <release|delete>
#       HttpListener::stop() of a listener ends while the server's destructor runs, before that stops the listeners: the
#       last reference to the server was released, or the server was deleted, in another thread
#   stops-worker.q deleted
#       a listener is deleted while its stop runs: the server leaves it out and stops the other ones
#   stops-worker.q deleted-request
#       the same while a request of the listener runs, which stops the server then
#   stops-worker.q stop-code <case>
#       code that a stop calls, or that runs in listenerStarted(), stops the server or a listener: the call returns, and
#       the stop is made.  "notify-server", "notify-listener", "notify-handler": the stop notification of listener A
#       stops the server, stops listener B, or removes the last handler of B, while a request of B waits for the stop of
#       A; "notify-immediate", "notify-bind": the same with stopImmediate() and stopListener(); "notify-inline":
#       "notify-server" with an inline request; "notify-reserved": "notify-handler" when another call has reserved
#       the stop of B, which has not begun; "override": the same as "notify-server" in A's override of
#       HttpListener::stop(); "handler-server", "handler-listener": the stop of a dedicated handler stops the server or
#       its listener; "started-server", "started-listener": listenerStarted() stops the server, or a listener with a
#       request that calls the server; "wait": waitStop() in a notification raises an exception, and a thread that the
#       notification starts can wait; "mark": a notification raised an exception in a stop in the main thread, which
#       waits for the next stop; "mark-error": the stop itself raised one
#   stops-worker.q reserved-delete
#       the server is deleted when a call is about to wait for the stop of a listener that stopListenerIDNoWait()
#       began: the call returns
#   stops-worker.q cancelled
#       the thread that stops a listener for stopListenerID() is cancelled before it begins: it stops the
#       listener all the same
#   stops-worker.q worker <listener|server>
#       a request that has the only handler thread waits for the stop of another listener that stopListenerIDNoWait()
#       began, or stops the server, while another request waits for a handler thread: that one gets a thread
#   stops-worker.q unbegun <stopListenerID|stopListener|stopListenerIDNoWait>
#       HttpListener::stop() is overridden and does not call the base method: the call, and another one that waits for
#       it, tell so, and the listener can be stopped again
#   stops-worker.q unbegun <server|handler|controller>
#       the same listener with a stop of the server, with the removal of its last handler, and with a stop
#       that the controller begins
#   stops-worker.q cross <first|second>
#       a request of the listener that was added first or second stops the server, and a request of the other listener
#       stops the listener of the first request
#   stops-worker.q mutual <2|3>
#       requests of as many listeners stop the next listener each, the last one the first listener
#   stops-worker.q inline <direct|both|handler|server|io> <first|second>
#       the same for two listeners when one request, which makes its call first or second, runs the stop in its own
#       thread with HttpListener::stop() or by removing the last handler; "both" requests call HttpListener::stop();
#       "server": it stops the server, and the other request calls HttpListener::stop(); "io": the controller runs it
#       inline
#   stops-worker.q waits
#       a request that stops another listener gets its result when that listener has served its request and is removed
#   stops-worker.q pair <reserved|own>
#       an HTTP/1.1 request of a TLS listener stops its QUIC listener while the TLS listener stops, whose stop has
#       reserved that of the QUIC listener; or the QUIC listener's stop has a thread of its own, and is waited for
#   stops-worker.q deleted-pair <tls|quic|quic-reserved>
#       the stop of a TLS listener runs the stop of its QUIC listener, which waits for an HTTP/3 request, and one of the
#       two listeners is deleted: "tls": the request stops listener B, one of whose requests waits for the stop of the
#       TLS listener; "quic": the request stops the TLS listener; "quic-reserved": the same when stopListenerIDNoWait()
#       has reserved the stop of the QUIC listener before
#   stops-worker.q pair-circle <tls-first|quic-first|quic-deleted>
#       an HTTP/3 request stops the TLS listener while a request of the TLS listener stops its QUIC listener, in the
#       given order: both calls return, and both listeners are stopped; "quic-deleted": as "tls-first", and the QUIC
#       listener is deleted before the second call
#   stops-worker.q release
#       the last reference to the server is released while stopListenerIDNoWait() stops a TCP listener that has a QUIC
#       listener
#   stops-worker.q listener
#       stopListenerID() has begun when the server stops: it returns when the listener has been removed
#   stops-worker.q partner
#       the same for a QUIC listener, whose stop the stop of its TCP listener begins
# prints one line for each result; a call that does not return is "HANGS", and ends the process with status 1

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"

%requires HttpServerUtil
%requires HttpServer
%requires HttpClientIo
%requires ../../../TestCertificates.qm

%exec-class StopsWorker

#! a hang guard only, never a timing assertion
const HangGuard = 20s;

#! how long an event is waited for that does not come when the calls run one after the other
const EventWait = 2s;

#! Counts the objects of this script's own classes, which hold one of these each
/** The last callback of a connection can release its listener when the stop of the server has returned.  The members of
    an object are released after its destructors, so that no code of its class runs any more when the count is lower
*/
class LiveObject {
    private:internal {
        static Counter live(0);
    }

    constructor() {
        live.inc();
    }

    destructor() {
        live.dec();
    }

    #! waits until none is left; returns True if there are any after the time of the hang guard
    static bool wait() {
        return live.waitForZero(HangGuard) != 0;
    }
}

#! A listener whose stop() can be observed and held
class HeldListener inherits HttpListener {
    public {
        #! reaches zero when the first call of stop() begins
        Counter begun(1);
        #! called with the number of the call (from 0) before the listener stops
        *code before_stop;
        #! called with the number of the call when the listener's own stop() has returned
        *code after_stop;
        #! if True, stop() does not call the base method
        bool skip_stop = False;
    }

    private {
        Sequence calls(0);
        LiveObject live();
    }

    constructor(HttpServer server, code handle_request, int id, Sequence sessions,
            hash<HttpListenerOptionInfo> info) : HttpListener(server, handle_request, id, sessions, info) {
    }

    stop(*bool silent) {
        int n = calls.next();
        if (!n) {
            begun.dec();
        }
        if (before_stop) {
            before_stop(n);
        }
        if (skip_stop) {
            return;
        }
        # read before the stop, in which the listener can be deleted
        *code after = after_stop;
        HttpListener::stop(silent);
        if (after) {
            after(n);
        }
    }
}

class HeldServer inherits HttpServer {
    public {
        hash<string, HeldListener> held;
        #! reaches zero when the deletion of the server begins
        Counter deleting(1);
        #! the destructor waits until this reaches zero, if it is set
        *Counter destructor_go;
        #! called when a listener has started
        *code<nothing(int)> on_started;
    }

    private {
        LiveObject live();
    }

    constructor(hash<HttpServerOptionInfo> opts) : HttpServer(opts) {
    }

    listenerStarted(int id, hash<auto> sinfo) {
        HttpServer::listenerStarted(id, sinfo);
        if (on_started) {
            on_started(id);
        }
    }

    destructor() {
        deleting.dec();
        if (destructor_go) {
            destructor_go.waitForZero(HangGuard);
        }
    }

    #! adds a listener on a free port of the loopback address
    hash<auto> listen(bool tls = False, bool h3 = False, *hash<HttpListenerOptionInfo> more) {
        hash<HttpListenerOptionInfo> info = <HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0};
        if (tls) {
            info += <HttpListenerOptionInfo>{
                "cert": new SSLCertificate(TestCertificates::CertPem),
                "key": new SSLPrivateKey(TestCertificates::KeyPem),
                "http_version": "auto",
                "enable_h3": h3,
            };
        }
        if (more) {
            info += more;
        }
        return addListener(info);
    }

    #! describes what the stop of the server does after the stops of its listeners
    string getStopState() {
        string pool = "running";
        try {
            threadPool.submit(sub () {});
        } catch (hash<ExceptionInfo> ex) {
            pool = ex.err;
        }
        return sprintf("%s, handler pool: %s", stopped ? "stopped" : "not stopped", pool);
    }

    private HttpListener getListener(HttpServer server, int id, hash<HttpListenerOptionInfo> info) {
        HeldListener l(server, \handleRequest(), id, seqSessions, info);
        held{id} = l;
        return l;
    }

    #! releases the listeners and the code that the test gave them
    clearHeld() {
        remove held;
    }
}

class CallHandler inherits AbstractHttpRequestHandler {
    public {
        #! reaches zero when the request runs
        Counter running(1);
        #! the request makes its call when this reaches zero
        Counter go(1);
        *code call;
        #! called for each request before it gets a handler thread
        *code counted;
        Queue results();
        #! the protocol of the request
        *string http_version;
        #! if the controller runs the requests inline
        bool inline_requests = False;
    }

    bool canHandleInline(hash<auto> cx, hash<auto> hdr) {
        if (counted) {
            counted();
        }
        return inline_requests;
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        http_version = cx."header-info".http3 ? "h3" : cx."header-info".http2 ? "h2" : "h1";
        if (inline_requests) {
            throw "TEST-ERROR", "the request was not run inline";
        }
        return run();
    }

    hash<HttpResponseInfo> handleInlineRequest(hash<auto> cx, hash<auto> hdr, *data body) {
        return run();
    }

    private hash<HttpResponseInfo> run() {
        running.dec();
        go.waitForZero(HangGuard);
        results.push(StopsWorker::getResult(remove call));
        return <HttpResponseInfo>{"code": 200, "body": "ok"};
    }
}

#! takes over the connection of its request until it is stopped
class DedicatedHandler inherits AbstractHttpSocketHandler {
    public {
        #! reaches zero when the handler has the connection
        Counter running(1);
        *code on_stop;
        Queue results();
    }

    private {
        Counter ended(1);
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        return <HttpResponseInfo>{"code": 101, "hdr": {"Upgrade": "test", "Connection": "Upgrade"}};
    }

    stop(softstring lid) {
        if (*code c = remove on_stop) {
            results.push(StopsWorker::getResult(c));
        }
        if (ended.getCount()) {
            ended.dec();
        }
        AbstractHttpSocketHandler::stop(lid);
    }

    private bool startImpl(softstring lid, hash<auto> cx, hash<auto> hdr, Socket s) {
        running.dec();
        ended.waitForZero(HangGuard);
        return True;
    }
}

class StopsWorker {
    constructor() {
        switch (ARGV[0]) {
            case "request":
                requestTest(ARGV[1], ARGV[2], ARGV[3]);
                break;
            case "notification":
                notificationTest();
                break;
            case "direct":
                directTest(ARGV[1]);
                break;
            case "deleted":
                deletedTest();
                break;
            case "deleted-request":
                deletedRequestTest();
                break;
            case "stop-code":
                stopCodeTest(ARGV[1]);
                break;
            case "reserved-delete":
                reservedDeleteTest();
                break;
            case "cancelled":
                cancelledTest();
                break;
            case "worker":
                workerTest(ARGV[1]);
                break;
            case "unbegun":
                switch (ARGV[1]) {
                    case "server": unbegunServerTest(); break;
                    case "error": unbegunErrorTest("TEST-ERROR"); break;
                    case "interruption": unbegunErrorTest("PROGRAM-INTERRUPTED"); break;
                    case "handler": unbegunHandlerTest(); break;
                    case "controller": unbegunControllerTest(); break;
                    default: unbegunTest(ARGV[1]); break;
                }
                break;
            case "cross":
                crossTest(ARGV[1]);
                break;
            case "mutual":
                mutualTest(ARGV[1].toInt());
                break;
            case "inline":
                inlineTest(ARGV[1], ARGV[2]);
                break;
            case "waits":
                waitsTest();
                break;
            case "pair":
                pairTest(ARGV[1]);
                break;
            case "pair-circle":
                pairCircleTest(ARGV[1]);
                break;
            case "deleted-pair":
                deletedPairTest(ARGV[1]);
                break;
            case "release":
                releaseTest();
                break;
            case "listener":
                listenerTest(False);
                break;
            case "partner":
                listenerTest(True);
                break;
            default:
                throw "ARG-ERROR", sprintf("unknown case: %y", ARGV[0]);
        }
        # the code of this script's classes cannot run when its Program has been deleted at the end of the script
        if (LiveObject::wait()) {
            printf("servers or listeners are left\n");
        }
    }

    static string getResult(code call) {
        try {
            call();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
        return "returned";
    }

    #! prints the result, or ends the process if there is none
    private static report(string what, Queue results) {
        string result;
        try {
            result = results.get(HangGuard);
        } catch (hash<ExceptionInfo> ex) {
            result = "HANGS";
        }
        printf("%s: %s\n", what, result);
        flush();
        if (result == "HANGS") {
            exit(1);
        }
    }

    #! starts a request in a thread of its own; returns when the handler runs it, with the count of the thread
    private static Counter startRequest(CallHandler h, string proto, int port, *bool tls) {
        Counter client = sendRequest(proto, port, tls);
        if (h.running.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the request does not run";
        }
        return client;
    }

    #! sends a request in a thread of its own; returns the count of the thread
    private static Counter sendRequest(string proto, int port, *bool tls) {
        Counter client(1);
        background sub () {
            on_exit client.dec();
            # the response can be lost, as the server closes its connections
            StopsWorker::getResult(sub () {
                hash<HttpClientConnectionManagerOptions> opts = <HttpClientConnectionManagerOptions>{
                    "accept_all_certs": True,
                    "request_timeout": HangGuard,
                };
                # a TLS connection negotiates the protocol otherwise
                if (tls || proto != "h1") {
                    opts.protocol = proto;
                }
                HttpClientIo::HttpClientConnectionManager mgr(opts);
                on_exit mgr.closeAll();
                mgr.request(sprintf("http%s://127.0.0.1:%d", (tls || proto != "h1") ? "s" : "", port), "GET", "/");
            });
        }();
        return client;
    }

    private requestTest(string proto, string stop, string call) {
        CallHandler h();
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.setDefaultHandler("call", h);
        hash<auto> a = server.listen(proto != "h1", proto == "h3");
        hash<auto> b = server.listen();
        HeldListener al = server.held{a.id};
        HeldListener bl = server.held{b.id};
        server.clearHeld();
        # the stop of B goes on when the server's stop is at A, for whose request it waits; it does not get there
        # before the request has ended if the request stops B in its own thread
        bl.before_stop = sub (int n) {
            al.begun.waitForZero(EventWait);
        };

        # the request's own reference: the variable has no value when the server is deleted
        HttpServer called = server;
        switch (call) {
            case "stopListenerID":
                h.call = sub () { called.stopListenerID(b.id); };
                break;
            case "stopListener":
                string name = server.getListeners(){b.id}.name;
                h.call = sub () { called.stopListener(name); };
                break;
            case "own":
                h.call = sub () { called.stopListenerID(a.id); };
                break;
            case "server":
                h.call = sub () { called.stop(); };
                break;
            case "server-now":
                h.call = sub () { called.stopImmediate(); };
                break;
            default:
                throw "ARG-ERROR", sprintf("unknown call: %y", call);
        }

        Counter client = startRequest(h, proto, a.port);

        Queue stops();
        if (stop == "stopNoWait") {
            server.stopNoWait();
        }
        Counter stopping(1);
        background sub () {
            stopping.dec();
            stops.push(StopsWorker::getResult(sub () {
                switch (stop) {
                    case "stop": server.stop(); break;
                    case "stopImmediate": server.stopImmediate(); break;
                    case "stopNoWait": server.waitStop(); break;
                    case "delete": delete server; break;
                    case "listener": server.stopListenerID(a.id); break;
                    default: throw "ARG-ERROR", sprintf("unknown stop: %y", stop);
                }
            }));
        }();
        stopping.waitForZero();
        # stopListenerID() raises an exception if the request's stop of the server has removed the listener before
        if (stop == "listener" && al.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the listener does not begin";
        }
        # the stop has most likely reached its waits when the request makes its call; the results are the same if not
        usleep(200ms);
        h.go.dec();
        report("request", h.results);
        report("server", stops);
        if (stop != "delete") {
            printf("listeners: %d\n", server.getListeners().size());
        }
        client.waitForZero(HangGuard);
        remove called;
        remove al.before_stop;
        remove bl.before_stop;
    }

    private notificationTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        list<int> ids;
        Queue results();
        for (int i = 0; i < 3; ++i) {
            ids += server.listen(False, False, <HttpListenerOptionInfo>{
                "stopc": sub (string name) {
                    # the listeners that have been removed raise INVALID-LISTENER-ERROR
                    map StopsWorker::getResult(sub () { server.stopListenerID($1); }), ids;
                    results.push("returned");
                },
            }).id;
        }
        server.clearHeld();
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        map report("notification", results), ids;
        report("server", stops);
        printf("listeners: %d\n", server.getListeners().size());
    }

    private directTest(string how) {
        Queue handoff();
        HeldListener l;
        Counter deleting;
        Counter go(1);
        {
            HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
            hash<auto> li = server.listen();
            server.listen();
            l = server.held{li.id};
            server.clearHeld();
            server.destructor_go = go;
            deleting = server.deleting;
            # the other thread gets the only reference
            handoff.push(server);
            remove server;
        }
        Queue stops();
        background sub () {
            HeldServer server = handoff.get();
            stops.push(StopsWorker::getResult(sub () {
                if (how == "release") {
                    remove server;
                } else {
                    delete server;
                }
            }));
        }();
        if (deleting.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the destructor of the server does not begin";
        }
        Queue results();
        background sub () {
            results.push(StopsWorker::getResult(sub () { l.stop(); }));
        }();
        report("listener", results);
        go.dec();
        report("server", stops);
    }

    private deletedTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        list<int> ids = map server.listen().id, xrange(3);
        HeldListener first = server.held{ids[0]};
        HeldListener last = server.held{ids[2]};
        server.clearHeld();
        # the stop of the first listener is held when it has begun: the server lists it until the stop has ended
        Counter stopping(1);
        Counter go(1);
        int first_id = ids[0];
        call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener x) {
            if (x.getID() == first_id) {
                stopping.dec();
                go.waitForZero(HangGuard);
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");
        server.stopListenerIDNoWait(first_id);
        if (stopping.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the listener does not begin";
        }
        delete first;
        string listed;
        string result = StopsWorker::getResult(sub () {
            listed = (map $1.toInt() - first_id, keys server.getListeners()).join(",");
        });
        printf("getListeners(): %s: %s\n", result, listed);
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        printf("last listener: %s\n", last.begun.waitForZero(HangGuard) ? "not stopped" : "stopped");
        go.dec();
        report("server", stops);
        printf("listeners: %d\n", server.getListeners().size());
    }

    private deletedRequestTest() {
        CallHandler h();
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.setDefaultHandler("call", h);
        hash<auto> a = server.listen();
        server.listen();
        HeldListener l = server.held{a.id};
        server.clearHeld();
        Counter client = startRequest(h, "h1", a.port);
        Counter waiting(1);
        int id = a.id;
        call_static_method("HttpServer::HttpListener", "dbgSetStopPhaseHook", sub (HttpListener x, string phase) {
            if (x.getID() == id && phase == "connections-closed") {
                waiting.dec();
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStopPhaseHook");
        server.stopListenerIDNoWait(id);
        if (waiting.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the listener does not wait for the request";
        }
        delete l;
        h.call = sub () { server.stop(); };
        h.go.dec();
        report("request", h.results);
        printf("listeners: %d\n", server.getListeners().size());
        client.waitForZero(HangGuard);
    }

    private stopCodeTest(string how) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        # what the code that a stop calls does
        *code call;
        Queue results();
        hash<HttpListenerOptionInfo> info = <HttpListenerOptionInfo>{
            "own_handlers_only": True,
            "stopc": sub (string name) {
                if (*code c = remove call) {
                    results.push(StopsWorker::getResult(c));
                }
            },
        };
        list<CallHandler> h = map new CallHandler(), xrange(2);
        h[1].inline_requests = how == "notify-inline";
        list<int> ids;
        list<int> ports;
        list<string> names;
        while (ids.size() < 2) {
            hash<auto> l = server.listen(False, False, info);
            ids += l.id;
            ports += l.port;
            names += l.name;
        }
        map server.addHandlerToListenerID(ids[$1], "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[$1]}),
            xrange(2);
        HeldListener a = server.held{ids[0]};
        HeldListener b = server.held{ids[1]};
        server.clearHeld();
        *Counter client;
        switch (how) {
            case "notify-server":
            case "notify-listener":
            case "notify-handler":
            case "notify-immediate":
            case "notify-bind":
            case "notify-reserved":
            case "notify-inline":
            case "override": {
                switch (how) {
                    case "notify-listener": call = sub () { server.stopListenerID(ids[1]); }; break;
                    case "notify-bind": call = sub () { server.stopListener(names[1]); }; break;
                    case "notify-handler":
                    case "notify-reserved":
                        call = sub () { server.removeHandlerFromListenerID(ids[1], h[1]); };
                        break;
                    case "notify-immediate": call = sub () { server.stopImmediate(); }; break;
                    default: call = sub () { server.stop(); }; break;
                }
                if (how == "override") {
                    code stop = remove call;
                    a.before_stop = sub (int n) {
                        if (!n) {
                            results.push(StopsWorker::getResult(stop));
                        }
                    };
                }
                client = startRequest(h[1], "h1", ports[1]);
                Counter go(1);
                if (how == "notify-reserved") {
                    b.before_stop = sub (int n) {
                        if (!n) {
                            go.waitForZero(HangGuard);
                        }
                    };
                    server.stopListenerIDNoWait(ids[1]);
                    if (b.begun.waitForZero(HangGuard)) {
                        throw "TEST-ERROR", "the stop of the listener is not called";
                    }
                }
                h[1].call = sub () { server.stopListenerID(ids[0]); };
                h[1].go.dec();
                report("code of the stop", results);
                report("request", h[1].results);
                go.dec();
                break;
            }
            case "handler-server":
            case "handler-listener": {
                DedicatedHandler dh();
                dh.on_stop = how == "handler-server" ? sub () { server.stop(); }
                    : sub () { server.stopListenerID(ids[0]); };
                server.addHandlerToListenerID(ids[0], "dedicated", <HttpHandlerConfigInfo>{
                    "path": "dedicated",
                    "handler": dh,
                });
                Socket s();
                s.connect(sprintf("127.0.0.1:%d", ports[0]), HangGuard);
                s.sendHTTPMessage("GET", "/dedicated", "1.1", {
                    "Host": "127.0.0.1",
                    "Upgrade": "test",
                    "Connection": "Upgrade",
                });
                if (dh.running.waitForZero(HangGuard)) {
                    throw "TEST-ERROR", "the handler does not get the connection";
                }
                background sub () {
                    results.push(StopsWorker::getResult(sub () { server.stopListenerID(ids[0]); }));
                }();
                report("code of the stop", dh.results);
                report("stopListenerID", results);
                break;
            }
            case "started-server":
            case "started-listener": {
                if (how == "started-listener") {
                    client = startRequest(h[0], "h1", ports[0]);
                    h[0].call = sub () { server.getListenerInfo(ids[1]); };
                }
                server.on_started = sub (int id) {
                    results.push(StopsWorker::getResult(sub () {
                        if (how == "started-server") {
                            server.stop();
                        } else {
                            server.stopListenerID(ids[0]);
                            a.begun.waitForZero(HangGuard);
                            h[0].go.dec();
                        }
                    }));
                };
                Queue added();
                background sub () {
                    # the result depends on the stop of the server
                    try {
                        server.listen();
                    } catch (hash<ExceptionInfo> ex) {
                    }
                    added.push("returned");
                }();
                report("listenerStarted", results);
                report("addListener", added);
                if (how == "started-listener") {
                    report("request", h[0].results);
                }
                break;
            }
            case "wait": {
                Queue thread();
                call = sub () {
                    background sub () {
                        thread.push(StopsWorker::getResult(sub () { server.stopListenerID(ids[1]); })
                            + (server.getListeners().hasKey(string(ids[1])) ? ", listed" : ", removed"));
                    }();
                    server.waitStop();
                };
                server.stopListenerID(ids[0]);
                report("code of the stop", results);
                report("its thread", thread);
                break;
            }
            case "mark":
            case "mark-error": {
                # in this thread
                if (how == "mark") {
                    call = sub () { throw "TEST-ERROR", "raised in the notification"; };
                    a.stop();
                } else {
                    call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener l) {
                        throw "TEST-ERROR", "raised in the stop";
                    });
                    results.push(StopsWorker::getResult(sub () { a.stop(); }));
                    call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");
                }
                report("code of the stop", results);
                server.stop();
                printf("server: %s\n", server.getStopState());
                break;
            }
        }
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () {
                if (how !~ /server|inline|immediate|override/) {
                    server.stopNoWait();
                }
                server.waitStop();
            }));
        }();
        report("server", stops);
        printf("listeners: %d\n", server.getListeners().size());
        if (client) {
            client.waitForZero(HangGuard);
        }
        server.on_started = NOTHING;
    }

    private reservedDeleteTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        int id = server.listen().id;
        HeldListener l = server.held{id};
        server.clearHeld();
        Counter go(1);
        l.before_stop = sub (int n) {
            if (!n) {
                go.waitForZero(HangGuard);
            }
        };
        server.stopListenerIDNoWait(id);
        if (l.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the listener is not called";
        }
        Counter waiting(1);
        # the wait begins when the server has been deleted
        Counter resume(1);
        call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook", bool sub (HttpServer s, int lid) {
            waiting.dec();
            resume.waitForZero(HangGuard);
            return False;
        });
        on_exit call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook");
        Queue results();
        background sub () {
            results.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        if (waiting.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the call does not wait";
        }
        Counter deleting = server.deleting;
        Queue deleted();
        background sub () {
            deleted.push(StopsWorker::getResult(sub () { delete server; }));
        }();
        if (deleting.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the server is not deleted";
        }
        go.dec();
        report("delete", deleted);
        resume.dec();
        report("stopListenerID", results);
    }

    private workerTest(string stop) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms, "max_handler_threads": 1});
        list<CallHandler> h = map new CallHandler(), xrange(2);
        list<hash<auto>> l = map server.listen(False, False, <HttpListenerOptionInfo>{
            "own_handlers_only": True,
        }), xrange(2);
        map server.addHandlerToListenerID(l[$1].id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[$1]}),
            xrange(2);
        HeldListener stopped = server.held{l[1].id};
        server.clearHeld();
        list<Counter> clients = (startRequest(h[0], "h1", l[0].port),);
        # the other request is known to the server, and has no handler thread
        Counter counted(1);
        h[1].counted = sub () { counted.dec(); };
        h[1].call = sub () {};
        h[1].go.dec();
        push clients, sendRequest("h1", l[1].port);
        if (counted.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the other request does not arrive";
        }
        # the request is given to the handler pool after the call above
        usleep(200ms);
        printf("other request: %s\n", h[1].running.getCount() ? "waits" : "runs");
        if (stop == "server") {
            # in the place of the wait for a listener's stop, which can wait for the other request
            call_static_method("HttpServer::HttpServer", "dbgSetControllerStopWaitHook", sub (HttpServer s, int n) {
                printf("in the stop: %s\n", h[1].running.waitForZero(HangGuard) ? "waits" : "runs");
            });
            h[0].call = sub () { server.stop(); };
        } else {
            server.stopListenerIDNoWait(l[1].id);
            if (stopped.begun.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the stop of the listener does not begin";
            }
            int id = l[1].id;
            h[0].call = sub () { server.stopListenerID(id); };
        }
        on_exit if (stop == "server") {
            call_static_method("HttpServer::HttpServer", "dbgSetControllerStopWaitHook");
        }
        h[0].go.dec();
        report("request 0", h[0].results);
        report("request 1", h[1].results);
        printf("listener: %s\n", stopped.isStopped() ? "stopped" : "not stopped");
        map $1.waitForZero(HangGuard), clients;
        server.stop();
    }

    private cancelledTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        int id = server.listen().id;
        server.listen();
        HeldListener l = server.held{id};
        server.clearHeld();
        # the thread that stops the listener for stopListenerID() is cancelled before it begins the stop
        l.before_stop = sub (int n) {
            if (!n) {
                int tid = gettid();
                Counter cancelled(1);
                background sub () {
                    on_exit cancelled.dec();
                    cancel_thread(tid);
                }();
                defer_thread_cancel(sub () { cancelled.waitForZero(HangGuard); });
            }
        };
        Queue results();
        background sub () {
            results.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        report("stopListenerID", results);
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
        printf("again: %s\n", StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        report("server", stops);
        printf("listeners: %d\n", server.getListeners().size());
        remove l.before_stop;
    }

    private unbegunTest(string call) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        int id = server.listen().id;
        string name = server.getListeners(){id}.name;
        server.listen();
        HeldListener l = server.held{id};
        server.clearHeld();
        l.skip_stop = True;
        # the first stop is held until the second call waits for it
        Counter go(1);
        l.before_stop = sub (int n) {
            if (!n) {
                go.waitForZero(HangGuard);
            }
        };
        code stop = sub () {
            switch (call) {
                case "stopListenerID": server.stopListenerID(id); break;
                case "stopListener": server.stopListener(name); break;
                case "stopListenerIDNoWait": server.stopListenerIDNoWait(id); break;
                default: throw "ARG-ERROR", sprintf("unknown call: %y", call);
            }
        };
        Queue first();
        background sub () {
            first.push(StopsWorker::getResult(stop));
        }();
        if (l.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop was not called";
        }
        Queue second();
        Counter waiting(1);
        background sub () {
            waiting.dec();
            second.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        waiting.waitForZero(HangGuard);
        # the second call has the same result if it does not wait yet when the first stop ends
        usleep(200ms);
        go.dec();
        report("first", first);
        report("second", second);
        Queue again();
        background sub () {
            again.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        report("again", again);
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
        l.skip_stop = False;
        background sub () {
            again.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        report("with the base method", again);
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
        printf("listeners: %d\n", server.getListeners().size());
        server.stop();
        remove l.before_stop;
    }

    private crossTest(string order) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        list<CallHandler> h = (new CallHandler(), new CallHandler());
        list<hash<auto>> l = map server.listen(False, False, <HttpListenerOptionInfo>{
            "own_handlers_only": True,
        }), xrange(2);
        map server.addHandlerToListenerID(l[$1].id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[$1]}),
            xrange(2);
        # the request of the listener "s" stops the server, and that of the other one, "o", stops the listener "s"
        int s = order == "first" ? 0 : 1;
        int o = 1 - s;
        server.clearHeld();
        h[s].call = sub () { server.stop(); };
        h[o].call = sub () { server.stopListenerID(l[s].id); };
        list<Counter> clients = map startRequest(h[$1], "h1", l[$1].port), xrange(2);
        h[s].go.dec();
        # the stop of the server waits for the other request now, which makes its call while that stop runs
        usleep(200ms);
        h[o].go.dec();
        report("the request that stops the listener", h[o].results);
        report("the request that stops the server", h[s].results);
        printf("listeners: %d\n", server.getListeners().size());
        map $1.waitForZero(HangGuard), clients;
    }

    private mutualTest(int n) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        list<CallHandler> h = map new CallHandler(), xrange(n);
        list<hash<auto>> l = map server.listen(False, False, <HttpListenerOptionInfo>{
            "own_handlers_only": True,
        }), xrange(n);
        map server.addHandlerToListenerID(l[$1].id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[$1]}),
            xrange(n);
        list<HeldListener> held = map server.held{$1.id}, l;
        server.clearHeld();
        list<Counter> clients = map startRequest(h[$1], "h1", l[$1].port), xrange(n);
        foreach int i in (xrange(n)) {
            int next = l[(i + 1) % n].id;
            h[i].call = sub () { server.stopListenerID(next); };
            h[i].go.dec();
            # the next call is made when the stop of this one has begun
            if (held[(i + 1) % n].begun.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the stop was not called";
            }
        }
        map report(sprintf("request %d", $1), h[$1].results), xrange(n);
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.waitStop(); }));
        }();
        report("listeners", stops);
        printf("listeners: %d\n", server.getListeners().size());
        map $1.waitForZero(HangGuard), clients;
    }

    #! two listeners with a handler of their own each, whose requests run
    private hash<auto> twoRequests(HeldServer server, bool io = False) {
        list<CallHandler> h = map new CallHandler(), xrange(2);
        h[0].inline_requests = io;
        list<hash<auto>> l = map server.listen(False, False, <HttpListenerOptionInfo>{
            "own_handlers_only": True,
        }), xrange(2);
        map server.addHandlerToListenerID(l[$1].id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[$1]}),
            xrange(2);
        list<HeldListener> held = map server.held{$1.id}, l;
        server.clearHeld();
        # an inline request can keep the controller from dispatching another one
        list<Counter> clients = map startRequest(h[$1], "h1", l[$1].port), (1, 0);
        return {"h": h, "l": l, "held": held, "clients": clients};
    }

    private inlineTest(string how, string order) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        hash<auto> t = twoRequests(server, how == "io");
        HttpListener l0 = t.held[0];
        HttpListener l1 = t.held[1];
        # the request of listener 0 stops listener 1 in its own thread
        t.h[0].call = sub () {
            switch (how) {
                case "handler": server.removeHandlerFromListenerID(t.l[1].id, t.h[1]); break;
                case "server": server.stop(); break;
                case "io": server.stopListenerID(t.l[1].id); break;
                default: l1.stop(); break;
            }
        };
        t.h[1].call = how == "both" || how == "server"
            ? sub () { l0.stop(); }
            : sub () { server.stopListenerID(t.l[0].id); };
        int f = order == "first" ? 0 : 1;
        t.h[f].go.dec();
        if (how == "server" && !f) {
            # the stop of the server waits for the other request before it stops the listeners
            usleep(300ms);
        } else if (t.held[1 - f].begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop was not called";
        }
        t.h[1 - f].go.dec();
        report("request 0", t.h[0].results);
        report("request 1", t.h[1].results);
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.waitStop(); }));
        }();
        report("listeners", stops);
        printf("listeners: %d\n", server.getListeners().size());
        map $1.waitForZero(HangGuard), t.clients;
    }

    private waitsTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        hash<auto> t = twoRequests(server);
        HeldListener l1 = t.held[1];
        int id = t.l[1].id;
        Queue state();
        bool served = False;
        t.h[0].call = sub () {
            server.stopListenerID(id);
            state.push(sprintf("served: %y stopped: %y listed: %y", served, l1.isStopped(),
                server.getListeners().hasKey(string(id))));
        };
        t.h[1].call = sub () { served = True; };
        t.h[0].go.dec();
        if (l1.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop was not called";
        }
        # a call that does not wait returns before the other request ends
        usleep(300ms);
        t.h[1].go.dec();
        report("the stopped listener", state);
        report("request 0", t.h[0].results);
        report("request 1", t.h[1].results);
        map $1.waitForZero(HangGuard), t.clients;
        server.stop();
    }

    private pairTest(string stop) {
        CallHandler h();
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.setDefaultHandler("call", h);
        server.listen();
        hash<auto> tls = server.listen(True, True);
        int quic = (select (map $1.toInt(), keys server.getListeners()), $1 > tls.id)[0];
        HeldListener tl = server.held{tls.id};
        HeldListener ql = server.held{quic};
        server.clearHeld();
        Queue state();
        h.call = sub () {
            server.stopListenerID(quic);
            state.push(ql.isStopped() ? "stopped" : "not stopped");
        };
        Counter client = startRequest(h, "h1", tls.port, True);
        printf("protocol: %s\n", h.http_version);
        Counter go(1);
        if (stop == "own") {
            ql.before_stop = sub (int n) {
                if (!n) {
                    go.waitForZero(HangGuard);
                }
            };
            server.stopListenerIDNoWait(quic);
            if (ql.begun.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the stop of the QUIC listener was not called";
            }
        }
        Counter reserved(1);
        call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener l) {
            if (l === tl) {
                reserved.dec();
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");
        # the stop of the TLS listener waits for its HTTP/1.1 request before it stops the QUIC listener
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stopListenerID(tls.id); }));
        }();
        if (tl.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the TLS listener was not called";
        }
        # the stop of the TLS listener has made its reservations then
        if (reserved.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the TLS listener did not begin";
        }
        h.go.dec();
        if (stop == "own") {
            # a call that does not wait returns before the stop of the QUIC listener goes on
            usleep(300ms);
            go.dec();
        }
        report("QUIC listener", state);
        report("request", h.results);
        report("stop", stops);
        printf("listeners: %d\n", server.getListeners().size());
        client.waitForZero(HangGuard);
        remove ql.before_stop;
    }

    private pairCircleTest(string order) {
        list<CallHandler> h = map new CallHandler(), xrange(2);
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        hash<auto> tls = server.listen(True, True);
        int quic = (select (map $1.toInt(), keys server.getListeners()), $1 > tls.id)[0];
        # the default handler is read when a request starts: each request has its own
        server.setDefaultHandler("call", h[0]);
        list<Counter> clients = (startRequest(h[0], "h3", tls.port, True),);
        server.setDefaultHandler("call", h[1]);
        clients += startRequest(h[1], "h1", tls.port, True);
        printf("protocols: %s %s\n", h[0].http_version, h[1].http_version);
        h[0].call = sub () { server.stopListenerID(tls.id); };
        h[1].call = sub () { server.stopListenerID(quic); };

        # the second request makes its call when the stop that the first one made has begun
        int first = order == "quic-first" ? 1 : 0;
        int first_id = first ? quic : tls.id;
        Counter begun(1);
        # the stop of the deleted listener is held until the second request waits for it: the listener is unknown later
        bool hold = False;
        Counter waits(1);
        call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook", bool sub (HttpServer s, int lid) {
            if (hold && lid == quic) {
                waits.dec();
            }
            return False;
        });
        on_exit call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook");
        call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener x) {
            if (x.getID() == first_id) {
                begun.dec();
                if (hold) {
                    waits.waitForZero(HangGuard);
                }
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");
        h[first].go.dec();
        if (begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the first stop did not begin";
        }
        Counter deleted();
        if (order == "quic-deleted") {
            HttpListener l = server.held{quic};
            server.clearHeld();
            first_id = quic;
            hold = True;
            begun.inc();
            deleted.inc();
            background sub () {
                on_exit deleted.dec();
                delete l;
            }();
            if (begun.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the stop of the deleted listener did not begin";
            }
        }
        h[1 - first].go.dec();
        report("HTTP/3 request", h[0].results);
        report("HTTP/1.1 request", h[1].results);
        if (deleted.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the listener is not deleted";
        }
        if (hold && waits.getCount()) {
            throw "TEST-ERROR", "the second request did not wait for the stop of the deleted listener";
        }
        map $1.waitForZero(HangGuard), clients;
        printf("listeners: %d\n", server.getListeners().size());
        server.stop();
    }

    private deletedPairTest(string deleted) {
        list<CallHandler> h = map new CallHandler(), xrange(2);
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.listen();
        hash<HttpListenerOptionInfo> own_only = <HttpListenerOptionInfo>{"own_handlers_only": True};
        hash<auto> b = server.listen(False, False, own_only);
        server.addHandlerToListenerID(b.id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h[1]});
        server.setDefaultHandler("call", h[0]);
        hash<auto> tls = server.listen(True, True);
        int quic = (select (map $1.toInt(), keys server.getListeners()), $1 > tls.id)[0];
        HeldListener l = server.held{deleted == "tls" ? tls.id : quic};
        server.clearHeld();
        Counter go(1);
        if (deleted == "quic-reserved") {
            # the first call of stop(), for stopListenerIDNoWait(), is held before the stop; the stop of the TLS
            # listener makes the second one, which stops the listener
            l.before_stop = sub (int n) {
                if (!n) {
                    go.waitForZero(HangGuard);
                }
            };
            server.stopListenerIDNoWait(quic);
            if (l.begun.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the stop of the QUIC listener was not called";
            }
        }
        # the listener that the HTTP/3 request stops
        int target = deleted == "tls" ? b.id : tls.id;
        list<Counter> clients = (startRequest(h[0], "h3", tls.port, True),);
        printf("protocol: %s\n", h[0].http_version);
        # the request of B waits for the stop of the TLS listener once this is zero
        Counter waits(1);
        # the hook is called for a call that would wait: the HTTP/3 request must not; it is recorded, and does not wait,
        # so that the test fails instead of hanging
        Queue state();
        call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook", bool sub (HttpServer s, int lid) {
            if (lid == target) {
                state.push("waits");
                return True;
            }
            waits.dec();
            return False;
        });
        on_exit call_static_method("HttpServer::HttpServer", "dbgSetListenerStopWaitHook");
        # the stop of the QUIC listener has begun, which waits for the HTTP/3 request
        Counter stopping(1);
        call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener x) {
            if (x.getID() == quic) {
                stopping.dec();
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");
        server.stopListenerIDNoWait(tls.id);
        if (stopping.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the QUIC listener did not begin";
        }
        if (deleted == "tls") {
            clients += startRequest(h[1], "h1", b.port);
            server.stopListenerIDNoWait(b.id);
            h[1].call = sub () { server.stopListenerID(tls.id); };
            h[1].go.dec();
            if (waits.waitForZero(HangGuard)) {
                throw "TEST-ERROR", "the request does not wait for the stop of the TLS listener";
            }
        }
        delete l;
        h[0].call = sub () {
            server.stopListenerID(target);
            state.push("does not wait");
        };
        h[0].go.dec();
        report("HTTP/3 request", state);
        report("its result", h[0].results);
        go.dec();
        if (deleted == "tls") {
            report("request of B", h[1].results);
        }
        map $1.waitForZero(HangGuard), clients;
        server.stop();
        printf("listeners: %d\n", server.getListeners().size());
    }

    private unbegunServerTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.listen();
        server.listen(True, True);
        list<HeldListener> held = server.held.values();
        server.clearHeld();
        foreach HeldListener l in (held) {
            l.skip_stop = True;
        }
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        report("server", stops);
        printf("stopped: %d of %d\nlisteners: %d\n", (select held, $1.isStopped()).size(), held.size(),
            server.getListeners().size());
    }

    #! the stop of each listener raises \a err before the base method is called
    private unbegunErrorTest(string err) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.listen();
        server.listen(True, True);
        list<HeldListener> held = server.held.values();
        server.clearHeld();
        foreach HeldListener l in (held) {
            l.before_stop = sub (int n) {
                throw err, "raised in HttpListener::stop()";
            };
        }
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        report("server", stops);
        printf("server: %s\n", server.getStopState());
        printf("stopped: %d of %d\n", (select held, $1.isStopped()).size(), held.size());
        foreach HeldListener l in (held) {
            remove l.before_stop;
        }
    }

    private unbegunControllerTest() {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        int id = server.listen().id;
        server.listen();
        HeldListener l = server.held{id};
        server.clearHeld();
        l.skip_stop = True;
        l.controllerStoppedAccepting("test");
        if (l.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop was not called";
        }
        Queue results();
        background sub () {
            results.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        report("stopListenerID", results);
        l.skip_stop = False;
        server.stop();
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
    }

    private unbegunHandlerTest() {
        CallHandler h();
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.listen();
        int id = server.listen(False, False, <HttpListenerOptionInfo>{"own_handlers_only": True}).id;
        server.addHandlerToListenerID(id, "call", <HttpHandlerConfigInfo>{"path": "", "handler": h});
        HeldListener l = server.held{id};
        server.clearHeld();
        l.skip_stop = True;
        Queue results();
        background sub () {
            results.push(StopsWorker::getResult(sub () { server.removeHandlerFromListenerID(id, h); }));
        }();
        report("remove", results);
        l.skip_stop = False;
        background sub () {
            results.push(StopsWorker::getResult(sub () { server.stopListenerID(id); }));
        }();
        report("stopListenerID", results);
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
        server.stop();
    }

    private releaseTest() {
        Queue handoff();
        {
            HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
            server.listen();
            hash<auto> li = server.listen(True, True);
            server.clearHeld();
            server.stopListenerIDNoWait(li.id);
            handoff.push(server);
            remove server;
        }
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { handoff.get(); }));
        }();
        report("server", stops);
    }

    private listenerTest(bool partner) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        hash<auto> li = server.listen(partner, partner);
        int id = li.id;
        if (partner) {
            id = (select keys server.getListeners(), $1.toInt() != li.id)[0].toInt();
        }
        HeldListener l = server.held{id};
        server.clearHeld();
        # the first call is that of stopListenerID(); it goes on when another call has begun the stop, or if none does
        Counter other(1);
        bool hold = True;
        Counter first_returned(1);
        l.before_stop = sub (int n) {
            if (!n) {
                other.waitForZero(EventWait);
                hold = False;
            }
        };
        l.after_stop = sub (int n) {
            if (!n) {
                first_returned.dec();
            }
        };
        # the other call stops the listener slowly: its stop waits here when it has begun
        call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook", sub (HttpListener x) {
            if (x.getID() == id && hold) {
                hold = False;
                other.dec();
                first_returned.waitForZero(EventWait);
                usleep(300ms);
            }
        });
        on_exit call_static_method("HttpServer::HttpListener", "dbgSetStoppingHook");

        Queue results();
        background sub () {
            string result = StopsWorker::getResult(sub () { server.stopListenerID(id); });
            results.push(result + (server.getListeners(){id} ? ", not removed" : ", removed"));
        }();
        if (l.begun.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the stop of the listener does not begin";
        }
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () {
                if (partner) {
                    server.stopListenerID(li.id);
                } else {
                    server.stop();
                }
            }));
        }();
        report("listener", results);
        report(partner ? "TCP listener" : "server", stops);
        remove l.before_stop;
        remove l.after_stop;
        server.stop();
    }
}
