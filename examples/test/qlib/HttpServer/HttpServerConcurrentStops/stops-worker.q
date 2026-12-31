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
#   stops-worker.q cancelled
#       the thread that stops a listener for stopListenerID() is cancelled before it begins: the server stops it
#   stops-worker.q cross <first|second>
#       a request of the listener that was added first or second stops the server, and a request of the other listener
#       stops the listener of the first request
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
    }

    private {
        LiveObject live();
    }

    constructor(hash<HttpServerOptionInfo> opts) : HttpServer(opts) {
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
        Queue results();
    }

    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s, hash<auto> cx, hash<auto> hdr,
            *data body) {
        running.dec();
        go.waitForZero(HangGuard);
        results.push(StopsWorker::getResult(remove call));
        return <HttpResponseInfo>{"code": 200, "body": "ok"};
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
            case "cancelled":
                cancelledTest();
                break;
            case "cross":
                crossTest(ARGV[1]);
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
    private static Counter startRequest(CallHandler h, string proto, int port) {
        Counter client(1);
        background sub () {
            on_exit client.dec();
            # the response can be lost, as the server closes its connections
            StopsWorker::getResult(sub () {
                hash<HttpClientConnectionManagerOptions> opts = <HttpClientConnectionManagerOptions>{
                    "accept_all_certs": True,
                    "request_timeout": HangGuard,
                };
                if (proto != "h1") {
                    opts.protocol = proto;
                }
                HttpClientIo::HttpClientConnectionManager mgr(opts);
                on_exit mgr.closeAll();
                mgr.request(sprintf("http%s://127.0.0.1:%d", proto == "h1" ? "" : "s", port), "GET", "/");
            });
        }();
        if (h.running.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the request does not run";
        }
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
        string result = results.get(HangGuard);
        printf("listener: %s\n", l.isStopped() ? "stopped" : "not stopped");
        Queue stops();
        background sub () {
            stops.push(StopsWorker::getResult(sub () { server.stop(); }));
        }();
        report("server", stops);
        printf("listeners: %d\n", server.getListeners().size());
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
