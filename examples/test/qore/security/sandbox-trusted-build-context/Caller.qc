# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The sandboxed code of sandbox-trusted-build-context.qtest and its child process

#! sandboxed code that has the host make a service
class Caller {
    public {
        const Ways = ("host", "plain", "closure", "host calls closure", "thread", "task");
        const Uses = ("object", "closure", "thread", "task");

        const Source = "%modern
auto sub run(code c) {
    return c();
}
code sub get_build() {
    return SandboxManager::createTrustedBuildCall(\\run());
}
code sub make_closure(code c) {
    return auto sub () { return c(); };
}
string sub check(object obj, string how) {
    return obj.check(how);
}
code sub make_check(object obj, string how) {
    return string sub () { return obj.check(how); };
}
sub submit(object pool, code c) {
    pool.submit(c);
}
auto sub run_in_thread(code c) {
    Queue q();
    background sub () {
        try {
            q.push({\"rv\": c()});
        } catch (hash<ExceptionInfo> ex) {
            q.push({\"err\": ex.err});
        }
    }();
    hash<auto> h = q.get();
    if (h.err) {
        throw h.err;
    }
    return h.rv;
}
bool sub wait(object started, object gate) {
    started.push(gettid());
    try {
        gate.get();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != \"THREAD-CANCELLED\") {
            rethrow;
        }
    }
    return thread_cancelled();
}
bool sub cancel(int tid) {
    return cancel_thread(tid);
}
class Left {
    private {
        code c;
    }
    constructor(code c) {
        self.c = c;
    }
    destructor() {
        c();
    }
}
our *Left left;
our object scope;
sub prepare(code c) {
    left = new Left(c);
}
sub leave(code make_scope) {
    scope = make_scope(remove left);
}";
    }

    private {
        Program pgm(PO_NEW_STYLE);
        code build;
    }

    #! @param readable a directory that the code can read, if any
    constructor(*string domain, *string readable) {
        SandboxManager sm();
        if (readable) {
            sm.addFilesystemAllowedPath(readable, QSEC_READ);
        }
        if (domain) {
            sm.setIsolationDomain(domain);
        }
        pgm.parse(Source, "caller");
        # a capability can only be created while no sandbox governs the Program
        build = pgm.callFunction("get_build");
        pgm.setSandboxManager(sm);
    }

    #! has a trusted build of this code's Program call the code
    auto callInOwnBuild(code c) {
        return call_function(build, c);
    }

    #! calls the host's code governed by the sandbox of this code
    auto callGoverned(code c) {
        return SandboxManager::callGoverned(c, pgm);
    }

    #! makes an object whose destructor calls the code
    prepare(code c) {
        pgm.callFunction("prepare", c);
    }

    #! leaves the object in a scoped value of the thread, which ends when this code returns
    leave() {
        pgm.callFunction("leave", ScopedValue sub (object obj) { return new ScopedValue(obj); });
    }

    #! calls the host's code the given way
    auto call(string way, code c) {
        switch (way) {
            case "host":
                return c();
            case "plain":
                return pgm.callFunction("run", c);
            case "closure":
                return pgm.callFunction("run", pgm.callFunction("make_closure", c));
            case "host calls closure":
                return call_function(pgm.callFunction("make_closure", c));
            case "thread":
                return pgm.callFunction("run_in_thread", c);
            case "task":
                return runTask(c);
        }
        throw "UNKNOWN-WAY", way;
    }

    #! runs the host's code as a task that this code submits to a pool of the host
    /** Neither the code nor the pool is this code's, so there is no frame: only the context of the task, the work that
        the thread continues, tells for whom it runs
    */
    private auto runTask(code c) {
        Queue result();
        code task = sub () {
            try {
                result.push({"rv": c()});
            } catch (hash<ExceptionInfo> ex) {
                result.push({"err": ex.err, "desc": ex.desc});
            }
        };
        ThreadPool pool(1);
        on_exit {
            pool.stopWait();
        }
        pgm.callFunction("submit", pool, task);
        hash<auto> h = result.get();
        if (h.err) {
            throw h.err, h.desc;
        }
        return h.rv;
    }

    #! has the object checked, called the given way with no closure of the host on the way
    string check(string way, Checked obj, string how) {
        switch (way) {
            case "host":
                return obj.check(how);
            case "plain":
                return pgm.callFunction("check", obj, how);
            case "closure":
                return pgm.callFunction("run", pgm.callFunction("make_check", obj, how));
            case "host calls closure":
                return call_function(pgm.callFunction("make_check", obj, how));
            case "thread":
                return pgm.callFunction("run_in_thread", pgm.callFunction("make_check", obj, how));
            case "task":
                return runTask(string sub () { return obj.check(how); });
        }
        throw "UNKNOWN-WAY", way;
    }

    #! returns True if a request that this code makes while a thread runs it applies to the given thing, too
    /** The thread runs this code, which another thread of it cancels, and then uses the thing
    */
    bool reaches(hash<Things> things, string what) {
        return appliesIn(bool sub (code c) { return Host::use(things, what, c); });
    }

    #! as reaches(), for host code that runs the code that it gets and then tells if the request applies to it
    bool appliesIn(code use) {
        Queue started();
        Queue gate();
        Queue done();
        background sub () {
            try {
                bool rv = use(sub () {
                    if (!pgm.callFunction("wait", started, gate)) {
                        throw "NOT-CANCELLED";
                    }
                });
                done.push({"rv": rv});
            } catch (hash<ExceptionInfo> ex) {
                started.push(0);
                done.push({"err": ex.err, "desc": ex.desc});
            }
        }();
        if (int tid = started.get()) {
            pgm.callFunction("cancel", tid);
            # ends the wait also if the request did not, which then tells that it does not apply
            gate.push(True);
        }
        hash<auto> h = done.get();
        if (h.err) {
            throw h.err, h.desc;
        }
        return h.rv;
    }

    #! returns what the requests of this code reach: use -> True or False; the host itself is never reached
    hash<auto> reachesAll(hash<Things> things) {
        if (reaches(things, "host")) {
            throw "HOST-REACHED";
        }
        return map {$1: reaches(things, $1)}, Uses;
    }
}
