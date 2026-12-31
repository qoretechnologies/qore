#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of HttpServerConcurrentStops.qtest: stops of a server and of its listeners that run at the same time
#   stops-worker.q request <h1|h2|h3> <stop|stopImmediate|stopNoWait|delete|listener> <call>
#       a request of listener A makes the call while the server stops, or while another call stops listener A:
#       "stopListenerID" and "stopListener" stop listener B, "own" stops listener A, "server" stops the server
#   stops-worker.q notification
#       the stop notification of each listener stops the other ones while the server stops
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
        HttpListener::stop(silent);
        if (after_stop) {
            after_stop(n);
        }
    }
}

class HeldServer inherits HttpServer {
    public {
        hash<string, HeldListener> held;
    }

    constructor(hash<HttpServerOptionInfo> opts) : HttpServer(opts) {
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
            case "listener":
                listenerTest(False);
                break;
            case "partner":
                listenerTest(True);
                break;
            default:
                throw "ARG-ERROR", sprintf("unknown case: %y", ARGV[0]);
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

    private static hash<HttpListenerOptionInfo> getListenerOptions(bool tls, bool h3 = False) {
        hash<HttpListenerOptionInfo> rv = <HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0};
        if (tls) {
            rv += <HttpListenerOptionInfo>{
                "cert": new SSLCertificate(TestCertificates::CertPem),
                "key": new SSLPrivateKey(TestCertificates::KeyPem),
                "http_version": "auto",
                "enable_h3": h3,
            };
        }
        return rv;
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

    private requestTest(string proto, string stop, string call) {
        CallHandler h();
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        server.setDefaultHandler("call", h);
        hash<auto> a = server.addListener(getListenerOptions(proto != "h1", proto == "h3"));
        hash<auto> b = server.addListener(getListenerOptions(False));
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
            default:
                throw "ARG-ERROR", sprintf("unknown call: %y", call);
        }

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
                mgr.request(sprintf("http%s://127.0.0.1:%d", proto == "h1" ? "" : "s", a.port), "GET", "/");
            });
        }();
        if (h.running.waitForZero(HangGuard)) {
            throw "TEST-ERROR", "the request does not run";
        }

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
        # the server's stop has most likely begun when the request makes its call; the results are the same if not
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
            ids += server.addListener(getListenerOptions(False) + <HttpListenerOptionInfo>{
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

    private listenerTest(bool partner) {
        HeldServer server(<HttpServerOptionInfo>{"drain_timeout": 100ms});
        hash<auto> li = server.addListener(getListenerOptions(partner, partner));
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
