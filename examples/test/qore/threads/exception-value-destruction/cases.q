#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# the cases of exception-value-destruction.qtest: each argument names a case, which ends threads while exceptions hold
# objects whose destructors run Qore code; the process ends normally, and so waits for its threads

%modern

#! writes its name when it is destroyed
class Named {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        stderr.printf("~%s\n", name);
    }
}

#! throws an exception that holds an object from its destructor
class Thrower {
    private {
        string name;
        int depth;
    }

    constructor(string name, int depth = 1) {
        self.name = name;
        self.depth = depth;
    }

    touch() {
        stderr.printf("+touched %s\n", name);
    }

    destructor() {
        throw "DESTRUCTOR", name, depth > 1
            ? new Thrower(name + "+", depth - 1)
            : new Named(name + " inner");
    }
}

#! saves an object in the thread-local data of the thread that destroys it
class Saver {
    private {
        auto value;
    }

    constructor(auto value) {
        self.value = value;
    }

    destructor() {
        save_thread_data("late", value);
    }
}

#! writes if the sandbox of the code that started the thread governs its destructor
class Governed {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        stderr.printf("+%s: sandboxed %y\n", name, SandboxManager::isSandboxed());
    }
}

#! does so too, and saves another one in the thread-local data
class GovernedSaver inherits Governed {
    constructor(string name) : Governed(name) {
    }

    destructor() {
        save_thread_data("late", new Governed("saved by " + name));
    }
}

#! starts a thread from its destructor
class Starter {
    destructor() {
        background started();
    }
}

#! takes a thread resource in its destructor
class ResourceTaker {
    destructor() {
        set_thread_resource(\free_resource(), "late resource");
    }
}

#! blocks in its destructor until the main thread has deleted the Program of the thread, then throws what it holds
class Blocker {
    private {
        Counter inside;
        Counter release;
        auto held;
    }

    constructor(Counter inside, Counter release, auto held) {
        self.inside = inside;
        self.release = release;
        self.held = held;
    }

    destructor() {
        inside.dec();
        release.waitForZero();
        throw "BLOCKER", "the Program has been deleted", held;
    }
}

#! set when the ending thread refused to save data
bool save_refused;

#! saves a RenewingThrower in the thread-local data when it is destroyed, until the thread refuses it
/** the exceptions are not in the checked output, as their number is not a promise
*/
class Renewer {
    destructor() {
        RenewingThrower value();
        try {
            save_thread_data("renewed", value);
        } catch (hash<ExceptionInfo> ex) {
            save_refused = True;
            stderr.printf("+refused %s\n", ex.err);
        }
    }
}

#! saves a new object of its class in the thread-local data when it is destroyed, until the thread refuses it
class DataRenewer {
    destructor() {
        if (save_refused) {
            return;
        }
        # held until the save is known to be refused: its destructor does nothing then
        DataRenewer value();
        try {
            save_thread_data("renewed", value);
        } catch (hash<ExceptionInfo> ex) {
            save_refused = True;
            stderr.printf("+refused\n");
        }
    }
}

#! throws an exception that holds a new Renewer when it is destroyed, so that the two follow each other for ever
class RenewingThrower {
    destructor() {
        if (!save_refused) {
            throw "renewed", "again", new Renewer();
        }
    }
}

#! sets a thread resource and adds a list of thread resources, which leaves the innermost list empty
class ResourceMarker {
    destructor() {
        set_thread_resource(\free_resource(), "outer resource");
        mark_thread_resources();
    }
}

thread_local auto local_value;

sub started() {
    stderr.printf("+started\n");
}

sub free_resource(string name) {
    throw "RESOURCE", name, new Named(name);
}

#! a thread resource whose cleanup sets it again
class RenewingResource inherits AbstractThreadResource {
    cleanup() {
        set_thread_resource(self);
    }
}

#! the resource of the case "object-renews", which the thread does not own
our RenewingResource renewing();

#! a connection pool that takes a connection again when the one that a thread did not release is cleaned up
class PoolConnection inherits AbstractPoolableResource {
    close() {
    }
}

class RenewingPool inherits AbstractConnectionPool {
    constructor() : AbstractConnectionPool() {
    }

    AbstractPoolableResource createResource() {
        return new PoolConnection();
    }

    resetResource(AbstractPoolableResource resource) {
        try {
            acquire();
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+refused %s\n", ex.err);
        }
    }
}

#! the pool of the case "pool-renews": it is used until the thread has released its resources
our RenewingPool renewing_pool();

#! the lock of the cases "lock-*": the Program is deleted, and the lock with it, after its threads have ended
our Mutex taken();

#! a thread resource handler that takes a lock, does not release it, and sets itself again
sub lock_and_renew(string name) {
    taken.lock();
    set_thread_resource(\lock_and_renew(), name);
}

#! takes a lock when it is destroyed and does not release it
class Locker {
    private {
        Mutex m;
    }

    constructor(Mutex m) {
        self.m = m;
    }

    destructor() {
        m.lock();
    }
}

#! a thread resource handler that sets itself again
sub renew_resource(string name) {
    set_thread_resource(\renew_resource(), name);
}

#! a thread resource handler that sets another one, which sets itself again, and runs the cleanup itself
sub renew_and_clean(string name) {
    set_thread_resource(\renew_resource(), name);
    throw_thread_resource_exceptions();
}

#! a thread resource handler that sets itself again and then a mark, which leaves the innermost list empty
sub renew_with_mark(string name) {
    set_thread_resource(\renew_with_mark(), name);
    mark_thread_resources();
}

#! a thread resource handler that uses the data of the thread and sets itself again until the last one
sub chain_resource(int i) {
    stderr.printf("+chain %d %s\n", i, get_thread_data("chain") ? "data" : "no data");
    if (i < 19) {
        set_thread_resource(\chain_resource(), i + 1);
    }
}

# the code of a child Program
const ProgramCode = "
class Named { private { string name; } constructor(string name) { self.name = name; }
    destructor() { stderr.printf(\"~%s\\n\", name); } }
Named sub make(string name) { return new Named(name); }
our auto kept;
sub keep(string name) { kept = new Named(name); }
sub renew(string name) { set_thread_resource(\\renew(), name); }
sub hold(auto value, Counter go) {
    background sub () {
        go.waitForZero();
        throw \"CODE\", \"own-program\", remove value;
    }();
}
sub start(*code get_data, Counter ready, *Counter go) {
    background sub () {
        if (get_data) {
            save_thread_data(\"data\", get_data());
        }
        ready.dec();
        if (go) {
            go.waitForZero();
        }
        throw \"CODE\", \"child\", new Named(\"child argument\");
    }();
}
";

# the Program of the case "thread-limit"
our *Program limited;

# the code of a child Program that can have one thread
const LimitedCode = "
class Starter {
    destructor() {
        try {
            background sub () {}();
            stderr.printf(\"+started\\n\");
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+refused %s\\n\", ex.err);
        }
    }
}
Starter sub make() { return new Starter(); }
sub start() { background sub () {}(); }
";

const Cases = {
    "object": sub () {
        background sub () { throw "CODE", "object", new Named("argument"); }();
    },
    "containers": sub () {
        background sub () {
            throw "CODE", "containers", ({"a": (1, new Named("in a hash"))}, new Named("in a list"));
        }();
    },
    "code-and-data": sub () {
        # the exception of the code and that of the thread-local data
        background sub () {
            save_thread_data("k", new Thrower("data"));
            throw "CODE", "code-and-data", new Named("argument");
        }();
    },
    "destructor-throws": sub () {
        background sub () { throw "CODE", "destructor-throws", new Thrower("thrower", 3); }();
    },
    "destructor-saves": sub () {
        # the data that a destructor saves while the exceptions are reported is released too
        background sub () { throw "CODE", "destructor-saves", new Saver(new Thrower("saved")); }();
    },
    "destructor-starts": sub () {
        background sub () { throw "CODE", "destructor-starts", new Starter(); }();
    },
    "destructor-takes": sub () {
        background sub () { throw "CODE", "destructor-takes", new ResourceTaker(); }();
    },
    "thread-data": sub () {
        background sub () { save_thread_data("k", new Thrower("data", 2)); }();
    },
    "thread-data-takes": sub () {
        # a resource that a destructor takes after the thread's resources were released
        background sub () { save_thread_data("k", new ResourceTaker()); }();
    },
    "thread-local": sub () {
        background sub () { local_value = new Thrower("local", 2); }();
    },
    "return-value": sub () {
        background Thrower sub () { return new Thrower("returned"); }();
    },
    "resource": sub () {
        background sub () {
            set_thread_resource(\free_resource(), "resource");
            throw "CODE", "resource", new Named("argument");
        }();
    },
    "captured": sub () {
        # the last reference to the object is the thread's, which goes on when this thread has released its own
        Counter go(1);
        {
            Thrower t("captured");
            background sub () { go.waitForZero(); t.touch(); }();
        }
        go.dec();
    },
    "resource-renews": sub () {
        background sub () { set_thread_resource(\renew_resource(), "renewed"); }();
    },
    "main-renews": sub () {
        set_thread_resource(\renew_resource(), "renewed");
    },
    "saved-data-renews": sub () {
        background sub () { save_thread_data("renewed", new DataRenewer()); }();
    },
    "marked-renews": sub () {
        background sub () { set_thread_resource(\renew_with_mark(), "marked"); }();
    },
    "program-renews": sub () {
        background sub () {
            {
                Program p(PO_NEW_STYLE, True);
                p.parse(ProgramCode, "child");
                p.callFunction("renew", "renewed");
                try {
                    delete p;
                } catch (hash<ExceptionInfo> ex) {
                    stderr.printf("%s: %s\n", ex.err, ex.desc);
                }
            }
            stderr.printf("+deleted\n");
            set_thread_resource(\free_resource(), "after");
        }();
    },
    "pool-task-renews": sub () {
        ThreadPool tp(1);
        tp.submit(sub () { set_thread_resource(\renew_resource(), "renewed"); });
        tp.submit(sub () {
            stderr.printf("+second task\n");
            set_thread_resource(\free_resource(), "second");
        });
        tp.stopWait();
    },
    "nested-renews": sub () {
        background sub () { set_thread_resource(\renew_and_clean(), "nested"); }();
    },
    "resource-chain": sub () {
        background sub () {
            save_thread_data("chain", new Named("chain data"));
            set_thread_resource(\chain_resource(), 0);
        }();
    },
    "object-renews": sub () {
        background sub () { set_thread_resource(renewing); }();
    },
    "pool-renews": sub () {
        background sub () { renewing_pool.acquire(); }();
    },
    "lock-taken": sub () {
        # the lock that a destructor takes is released at the end of the thread
        background sub () { save_thread_data("k", new Locker(taken)); }();
    },
    "lock-renews": sub () {
        # each lock that the handler takes is released, also the one taken when the handler is refused
        background sub () { set_thread_resource(\lock_and_renew(), "locked"); }();
    },
    "data-renews": sub () {
        background sub () { throw "CODE", "data-renews", new Renewer(); }();
    },
    "nested-resources": sub () {
        background sub () { save_thread_data("k", new ResourceMarker()); }();
    },
    "last-program": sub () {
        # the thread releases the last reference to a Program that is not its own with its exception
        background sub () {
            Program p(PO_NEW_STYLE, True);
            p.parse(ProgramCode, "child");
            p.callFunction("keep", "global");
            throw "CODE", "last-program", p;
        }();
    },
    "own-program": sub () {
        # the thread releases the last reference to its own Program with its exception
        Counter go(1);
        {
            Program p(PO_NEW_STYLE, True);
            p.parse(ProgramCode, "child");
            p.callFunction("keep", "global");
            p.callFunction("hold", p, go);
        }
        go.dec();
    },
    "foreign-thread": sub () {
        # only a debug build can run code in a foreign thread
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            return;
        }
        call_function("dbg_run_in_foreign_thread", sub () {
            set_thread_resource(\free_resource(), "foreign resource");
            save_thread_data("k", new Thrower("foreign data", 2));
        });
    },
    "exit-handler": sub () {
        Program p(PO_NEW_STYLE, True);
        p.parse(ProgramCode, "child");
        p.setThreadEntryHandler(auto sub () { return 1; }, sub (auto v) {
            throw "EXIT", "handler", new Named("exit handler");
        });
        Counter ready(1);
        # the thread goes on when the output of this thread has been written
        Counter go(1);
        try {
            p.callFunction("start", NOTHING, ready, go);
        } catch (hash<ExceptionInfo> ex) {
            # the exit handler of the call from this thread
            stderr.printf("caught %s\n", ex.err);
        }
        go.dec();
    },
    "thread-limit": sub () {
        # the values of the exit handler's exceptions are destroyed while the thread still counts against its thread
        # limit; the Program is global, so it is there until the thread has ended
        limited = new Program(PO_NEW_STYLE);
        SandboxManager sm();
        sm.setMaxThreads(1);
        limited.setSandboxManager(sm);
        limited.parse(LimitedCode, "child");
        int tid = gettid();
        int thrown = 0;
        limited.setThreadEntryHandler(auto sub () { return 1; }, sub (auto v) {
            # once, and not for the calls from this thread; the destructor enters the Program again
            if (gettid() != tid && !thrown++) {
                throw "EXIT", "handler", limited.callFunction("make");
            }
        });
        limited.callFunction("start");
    },
    "deleted-code-program": sub () {
        # only a debug build can start a thread for code that runs in another Program than the one that compiled it
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            return;
        }
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(new SandboxManager());
        p.parse("our auto kept; sub keep(auto v) { kept = v; }", "child");
        p.callFunction("keep", new GovernedSaver("kept"));
        # the thread inherits the sandbox of the Program that compiled its code, and holds that Program: the deletion
        # takes effect at the thread's end
        call_function("dbg_start_foreign_code_thread", p, sub () {
            save_thread_data("k", new Governed("data"));
            delete p;
            stderr.printf("+deletion requested\n");
        });
    },
    "deleted-program": sub () {
        Counter inside(1);
        Counter release(1);
        Counter ready(1);
        {
            Program p(PO_NEW_STYLE, True);
            p.parse(ProgramCode, "child");
            auto held = p.callFunction("make", "of the deleted Program");
            p.callFunction("start", Blocker sub () { return new Blocker(inside, release, remove held); }, ready);
            inside.waitForZero();
        }
        release.dec();
    },
    "thread-pool": sub () {
        ThreadPool tp(1);
        tp.submit(sub () {
            save_thread_data("k", new Thrower("pool data", 2));
            throw "CODE", "thread-pool", new Named("argument");
        });
        tp.stopWait();
    },
    "call-async": sub () {
        # the thread goes on when this thread has released the Future, which holds the exception too
        Counter go(1);
        call_async(sub () {
            go.waitForZero();
            save_thread_data("k", new Thrower("async data", 2));
            throw "CODE", "call-async", new Named("argument");
        });
        go.dec();
    },
    "main-thread": sub () {
        save_thread_data("k", new Thrower("main data", 2));
        set_thread_resource(\free_resource(), "main resource");
    },
};

foreach string name in (ARGV) {
    call_function(Cases{name});
}
printf("end\n");
