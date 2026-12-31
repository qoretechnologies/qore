#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of the HttpServerStopRestrictedCaller-<n>.qtest tests:
#   stop-worker.q <caller> <owner> [fail|limits|deleted|deleted-in-request]
# - caller: the Program that stops the server: "trusted", "options" (it may not control threads), "code-safety" (the
#   same in a sandbox of the level QSEL_CODE_SAFETY), or "isolated" (in a sandbox of the default level)
# - owner: "own" if that Program makes the server, "host" if the host does
# - fail: the threads that are started for the stops end with an exception before they run them
# - limits: only the stops of a Program that is interrupted when the thread has started, or that can start no thread
# - deleted: only the stops that wait for a stop in progress while another thread deletes the server
#   (trusted callers only, as the hooks that order the threads must not hold objects of a sandbox)
# - deleted-in-request: the same for the stops that a request makes (made by the host for any <caller>)
# prints one "<call>=<result>" line for each call: "stopped", "HANGS", or what is wrong

%modern

%requires HttpServer

#! a hang guard only, never a timing assertion
const HangGuard = 20s;

const CallerSource = "%modern
%requires HttpServer

class OwnServer inherits HttpServer {
    constructor(hash<HttpServerOptionInfo> opts) : HttpServer(opts) {
    }
}

HttpServer sub make(bool own_class) {
    hash<HttpServerOptionInfo> opts();
    HttpServer rv = own_class ? new OwnServer(opts) : new HttpServer(opts);
    # two listeners, so that a listener that is stopped is not the last
    map rv.addListener(<HttpListenerOptionInfo>{\"node\": \"127.0.0.1\", \"service\": 0, \"name\": $1}),
        (\"first\", \"second\");
    return rv;
}

string sub check(HttpServer server, int expected) {
    int n = server.getListeners().size();
    return n == expected ? \"stopped\" : sprintf(\"%d listeners\", n);
}

hash<auto> sub getFirst(HttpServer server) {
    return server.getListeners().firstValue();
}

const Calls = {
    \"stop\": string sub (HttpServer server) { server.stop(); return check(server, 0); },
    \"stopImmediate\": string sub (HttpServer server) { server.stopImmediate(); return check(server, 0); },
    \"stopNoWait\": string sub (HttpServer server) {
        server.stopNoWait();
        server.waitStop();
        return check(server, 0);
    },
    \"stopListener\": string sub (HttpServer server) {
        server.stopListener(getFirst(server).name);
        return check(server, 1);
    },
    \"stopListenerID\": string sub (HttpServer server) {
        server.stopListenerID(getFirst(server).id);
        return check(server, 1);
    },
    \"stopListenerIDNoWait\": string sub (HttpServer server) {
        int id = getFirst(server).id;
        server.stopListenerIDNoWait(id);
        try {
            # waits for the stop that was started, which can have ended
            server.stopListenerID(id);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != \"INVALID-LISTENER-ERROR\") {
                rethrow;
            }
        }
        return check(server, 1);
    },
    \"listener, then stop twice\": string sub (HttpServer server) {
        server.stopListenerID(getFirst(server).id);
        server.stop();
        server.stop();
        return check(server, 0);
    },
    \"stop, then delete\": string sub (HttpServer server) { server.stop(); delete server; return \"stopped\"; },
    \"delete\": string sub (HttpServer server) { delete server; return \"stopped\"; },
};

string sub run(string call, HttpServer server) {
    return Calls{call}(server);
}

list<string> sub getCalls() {
    return keys Calls;
}
";

Program sub get_caller(string caller, *SandboxManager sm) {
    Program p(PO_NEW_STYLE | (caller == "trusted" ? 0 : PO_NO_THREAD_CONTROL | PO_NO_CHILD_PO_RESTRICTIONS));
    if (caller == "code-safety" || caller == "isolated") {
        sm = sm ?? new SandboxManager();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setNetworkBindDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(True);
        if (caller == "code-safety") {
            sm.setEnforcementLevel(QSEL_CODE_SAFETY);
        }
        p.setSandboxManager(sm);
    }
    p.loadModule("HttpServer");
    p.parse(CallerSource, "caller");
    return p;
}

#! runs the code in a thread and returns its result
string sub guard(code<string()> c) {
    Queue result();
    background sub () {
        try {
            result.push(c());
        } catch (hash<ExceptionInfo> ex) {
            result.push(ex.err + ": " + ex.desc);
        }
    }();
    try {
        return result.get(HangGuard);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "QUEUE-TIMEOUT") {
            rethrow;
        }
        return "HANGS";
    }
}

#! the Program is interrupted when the thread has started, or the limit of its sandbox allows no thread
/** @return True if a call hangs
*/
bool sub check_limits(string caller) {
    bool hangs = False;
    foreach string call in (("stop", "stopListenerID")) {
        foreach bool interrupt in ((False, True)) {
            SandboxManager sm();
            Program p = get_caller(caller, sm);
            HttpServer server = p.callFunction("make", False);
            Sequence stops(0);
            Sequence started(0);
            call_static_method("HttpServer", "dbgSetRunStopEndHook", sub (HttpServer s) { stops.next(); });
            call_static_method("HttpServer", "dbgSetStopThreadHook", sub () {
                if (!started.next() && interrupt) {
                    sm.requestInterrupt();
                }
            });
            if (!interrupt) {
                # the thread that makes the call is the one that the limit allows
                sm.setMaxThreads(1);
            }
            string result = guard(string sub () { return p.callFunction("run", call, server); });
            sm.setMaxThreads(0);
            printf("%s, %s=%s\n", call, interrupt ? "interrupted" : "no thread", result =~ x/^([^:]+)/[0]);
            printf("threads=%d\n", started.getCurrent());
            if (!interrupt) {
                # the stop of the server runs once; an interrupted call returns before the stop has ended
                printf("server stops=%d\n", stops.getCurrent());
            }
            string deleted = guard(string sub () { delete server; return "deleted"; });
            printf("delete=%s\n", deleted);
            flush();
            hangs = hangs || result == "HANGS" || deleted == "HANGS";
        }
    }
    return hangs;
}

#! a handler whose requests run until they are released
class HeldHandler inherits AbstractHttpRequestHandler {
    public {
        Counter held(1);
        Counter release(1);
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        held.dec();
        release.waitForZero();
        return makeResponse(200, "ok");
    }
}

#! a handler whose requests run the given code
class StopHandler inherits AbstractHttpRequestHandler {
    private {
        code<nothing()> run;
    }

    constructor(code<nothing()> run) {
        self.run = run;
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        run();
        return makeResponse(200, "ok");
    }
}

#! the module must not keep the hooks, which have variables of this program
sub clear_hooks() {
    map call_static_method("HttpServer", $1), ("dbgSetListenerStopWaitHook", "dbgSetStopInProgressWaitHook",
        "dbgSetStopClaimedHook");
}

#! a call waits for the stop that another call runs; the server is deleted before the call starts its wait
/** @return True if a call hangs
*/
bool sub check_deleted(string caller) {
    on_exit clear_hooks();
    Program p = get_caller(caller);
    bool hangs = False;
    foreach string call in (("stopImmediate", "stopListenerID")) {
        HeldHandler handler();
        HttpServer server = p.callFunction("make", False);
        server.setDefaultHandler("held", handler);
        hash<auto> first = server.getListeners().firstValue();
        background sub () {
            try {
                new HTTPClient({"url": "http://127.0.0.1:" + first.port, "timeout": HangGuard}).get("/");
            } catch (hash<ExceptionInfo> ex) {
                # the stop can close the connection
            }
        }();
        handler.held.waitForZero(HangGuard);
        Queue deleted();
        code<nothing()> delete_server = sub () {
            background sub () {
                deleted.push(guard(string sub () { delete server; return "deleted"; }));
            }();
            handler.release.dec();
            deleted.push(deleted.get(HangGuard));
        };
        call_static_method("HttpServer", "dbgSetListenerStopWaitHook", *bool sub (HttpServer s, int id) {
            delete_server();
        });
        call_static_method("HttpServer", "dbgSetStopInProgressWaitHook", sub (HttpServer s) { delete_server(); });
        # the first stop is claimed before the second call
        Counter claimed(1);
        call_static_method("HttpServer", "dbgSetStopClaimedHook", sub (HttpServer s) { claimed.dec(); });
        Queue results();
        code<nothing()> run_stop = sub () {
            results.push(guard(string sub () {
                if (call == "stopImmediate") {
                    server.stopImmediate();
                } else {
                    server.stopListenerID(first.id);
                }
                return "stopped";
            }));
        };
        background run_stop();
        claimed.waitForZero(HangGuard);
        background run_stop();
        list<string> two = map results.get(), xrange(2);
        printf("%s=%s\n", call, two.join(","));
        printf("delete=%s\n", deleted.get(HangGuard));
        flush();
        hangs = hangs || inlist("HANGS", two);
    }
    return hangs;
}

#! a server that tells when its deletion has started
class DeletedServer inherits HttpServer {
    public {
        Counter deleting(1);
    }

    constructor() : HttpServer(<HttpServerOptionInfo>{}) {
    }

    destructor() {
        deleting.dec();
    }
}

#! a request waits for the stop that another call runs; the deletion of the server starts before it starts its wait
/** The stop, or the deletion, waits for the request, which must not wait for them unless the server can release it

    @return True if a call hangs
*/
bool sub check_deleted_in_request() {
    on_exit clear_hooks();
    bool hangs = False;
    foreach string call in (("stopImmediate", "stopListenerID", "stopListenerID of its own listener",
            "stopListenerID of another server")) {
        HeldHandler other();
        DeletedServer server();
        Counter deleting = server.deleting;
        list<hash<auto>> l = map server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}),
            xrange(2);
        int id = call == "stopListenerID of its own listener" ? l[0].id : l[1].id;
        # the deletion doesn't wait for a request of another server, and ends before the call starts its wait
        *HttpServer other_server;
        if (call == "stopListenerID of another server") {
            other_server = new HttpServer(<HttpServerOptionInfo>{});
        }
        Queue deleted();
        Counter once(1);
        code<nothing()> delete_server = sub () {
            # the destructor can call the hook as well
            if (!once.getCount()) {
                return;
            }
            once.dec();
            background sub () {
                deleted.push(guard(string sub () { delete server; return "deleted"; }));
            }();
            deleting.waitForZero(HangGuard);
            # the stop can end now
            other.release.dec();
            if (other_server) {
                deleted.push(deleted.get(HangGuard));
            }
        };
        call_static_method("HttpServer", "dbgSetListenerStopWaitHook", *bool sub (HttpServer s, int lid) {
            delete_server();
        });
        call_static_method("HttpServer", "dbgSetStopInProgressWaitHook", sub (HttpServer s) { delete_server(); });
        Counter claimed(1);
        call_static_method("HttpServer", "dbgSetStopClaimedHook", sub (HttpServer s) {
            if (claimed.getCount()) {
                claimed.dec();
            }
        });
        code<string()> run_stop = string sub () {
            if (call == "stopImmediate") {
                server.stopImmediate();
            } else {
                server.stopListenerID(id);
            }
            return "stopped";
        };
        Queue results();
        StopHandler handler(sub () {
            # another thread stops first; the request on the other listener keeps its stop from ending
            background sub () { results.push(guard(run_stop)); }();
            claimed.waitForZero(HangGuard);
            string rv;
            try {
                rv = run_stop();
            } catch (hash<ExceptionInfo> ex) {
                rv = ex.err;
            }
            results.push("request: " + rv);
            # also if the call returned without a wait
            delete_server();
        });
        server.setHandler("other", "/other", NOTHING, other);
        int port = l[0].port;
        if (other_server) {
            other_server.setDefaultHandler("stop", handler);
            port = other_server.addListener(<HttpListenerOptionInfo>{"node": "127.0.0.1", "service": 0}).port;
        } else {
            server.setDefaultHandler("stop", handler);
        }
        code<nothing(string, int)> send = sub (string path, int port) {
            try {
                new HTTPClient({"url": "http://127.0.0.1:" + port, "timeout": HangGuard}).get(path);
            } catch (hash<ExceptionInfo> ex) {
                # the stop can close the connection
            }
        };
        background send("/other", l[1].port);
        other.held.waitForZero(HangGuard);
        background send("/", port);
        list<string> two;
        try {
            two = sort(map results.get(2 * HangGuard), xrange(2));
        } catch (hash<ExceptionInfo> ex) {
            two = ("HANGS",);
        }
        printf("%s=%s\n", call, two.join(","));
        printf("delete=%s\n", deleted.get(2 * HangGuard));
        flush();
        if (inlist("HANGS", two)) {
            hangs = True;
            break;
        }
    }
    return hangs;
}

sub main() {
    string caller = ARGV[0];
    if (ARGV[2] == "deleted-in-request") {
        if (check_deleted_in_request()) {
            exit(1);
        }
        return;
    }
    if (ARGV[2] == "deleted") {
        if (check_deleted(caller)) {
            exit(1);
        }
        return;
    }
    if (ARGV[2] == "limits") {
        if (check_limits(caller)) {
            exit(1);
        }
        return;
    }
    Program p = get_caller(caller);
    Program owner = ARGV[1] == "own" ? p : get_caller("trusted");
    # the number of threads that the hook ended
    Sequence ended(0);
    if (ARGV[2] == "fail") {
        # by name: a release build of the library has no such method
        call_static_method("HttpServer", "dbgSetStopThreadHook", sub () {
            ended.next();
            throw "STOP-THREAD-TEST", "the thread ends before the stop";
        });
    }
    bool hangs = False;
    foreach string call in (p.callFunction("getCalls")) {
        # a sandbox of the default level refuses to delete an object of the host
        if (call =~ /delete/ && caller == "isolated" && ARGV[1] == "host") {
            continue;
        }
        foreach bool own_class in ((False, True)) {
            string result = guard(string sub () {
                return p.callFunction("run", call, owner.callFunction("make", own_class));
            });
            printf("%s%s=%s\n", call, own_class ? " of a subclass" : "", result);
            flush();
            hangs = hangs || result == "HANGS";
        }
    }
    # two threads stop the same server
    HttpServer server = owner.callFunction("make", False);
    Queue results();
    for (int i = 0; i < 2; ++i) {
        background sub () { results.push(guard(string sub () { return p.callFunction("run", "stop", server); })); }();
    }
    list<string> two = map results.get(), xrange(2);
    printf("stop in two threads=%s\n", two.join(","));
    printf("ended threads=%s\n", ended.getCurrent() ? "some" : "none");
    flush();
    if (hangs || inlist("HANGS", two)) {
        # the threads that wait forever would keep the process
        exit(1);
    }
}

main();
