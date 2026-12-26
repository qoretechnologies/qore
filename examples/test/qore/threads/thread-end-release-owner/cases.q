#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The cases of thread-end-release-owner.qtest: a child Program sets a thread resource handler (or saves thread-local
# data) that it renews each time that it is released, and that holds an object of the main Program; when the child's
# renewals are refused, the object is released, and its destructor takes a resource and saves data (qore#9751).

%modern
%enable-all-warnings

#! an object of the main Program, whose destructor takes a thread resource and saves thread-local data
class HostObject {
    destructor() {
        try {
            set_thread_resource(\host_cleanup(), "host");
            stderr.printf("+host resource set\n");
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+host resource refused: %s\n", ex.err);
        }
        try {
            save_thread_data("host", 1);
            stderr.printf("+host data %s\n", get_thread_data("host") ? "saved" : "dropped");
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+host data refused: %s\n", ex.err);
        }
    }
}

#! the handler of the resource of the main Program
sub host_cleanup(string name) {
    stderr.printf("+host cleanup ran\n");
}

#! the code of the child Program
const ChildCode = "
sub renew(auto arg) {
    set_thread_resource(\\renew(), arg);
}
sub arm(auto arg) {
    set_thread_resource(\\renew(), arg);
}
our bool refused = False;
class DataRenewer {
    private { auto arg; }
    constructor(auto arg) { self.arg = arg; }
    destructor() {
        if (refused) {
            return;
        }
        # the new object is held until the save is known to be refused: a refused object does nothing when it is
        # destroyed (a refused argument would be destroyed before the next statement runs)
        DataRenewer next(arg);
        try {
            save_thread_data(\"renewed\", next);
        } catch (hash<ExceptionInfo> ex) {
            refused = True;
        }
    }
}
sub arm_data(auto arg) {
    save_thread_data(\"renewed\", new DataRenewer(arg));
}
";

#! the code of a Program without a manager: in the case "governed-release", the destructor of its object is the first
#! code of it that the ending thread runs
const HostCode = "
class HostObject {
    destructor() {
        stderr.printf(\"+host destructor runs\\n\");
        try {
            set_thread_resource(\\host_cleanup(), \"host\");
            stderr.printf(\"+host resource set\\n\");
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+host resource refused: %s\\n\", ex.err);
        }
        try {
            save_thread_data(\"host\", 1);
            # the host's own save must really take: a refused save is silent (no exception), so report it saved only
            # when the value is there, or a silent refusal would look like success (qore#9751)
            if (get_thread_data(\"host\") == 1) {
                stderr.printf(\"+host data saved\\n\");
            } else {
                stderr.printf(\"+host data dropped silently\\n\");
            }
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf(\"+host data refused: %s\\n\", ex.err);
        }
    }
}
sub host_cleanup(string name) {
    stderr.printf(\"+host cleanup ran\\n\");
}
object sub make() {
    return new HostObject();
}
";

#! the code of a Program with a manager that renews its thread-local data each time that it is released, and then
#! releases the object that it holds
const GovernedCode = "
our bool stop = False;
our auto pending;
class Renewer {
    private { auto host; }
    constructor(auto host) { self.host = host; }
    destructor() {
        if (stop) {
            return;
        }
        Renewer next(remove host);
        save_thread_data(\"r\", next);
        # the save is refused silently (qore#9751): detect it to release the host object and stop
        if (get_thread_data(\"r\") != next) {
            stop = True;
            stderr.printf(\"+governed refused silently\\n\");
            next.releaseHost();
        }
    }
    releaseHost() {
        remove host;
    }
}
sub set_host(object host) {
    pending = host;
}
sub arm() {
    save_thread_data(\"r\", new Renewer(remove pending));
}
sub start() {
    background arm();
}
";

#! the code of a Program with a manager whose object is the argument of a resource of the main Program: its destructor
#! has the main Program set the next one each time that it is released
const ArgumentCode = "
our bool refused = False;
our int stores = 0;
our auto keep;
class Argument {
    destructor() {
        if (refused) {
            return;
        }
        # held until the resource is known to be refused: a refused object does nothing when it is destroyed
        Argument next();
        try {
            keep(next);
            ++stores;
        } catch (hash<ExceptionInfo> ex) {
            refused = True;
            stderr.printf(\"+governed refused after %d passes: %s\\n\", stores, ex.err);
        }
    }
}
sub init(auto keep_function) {
    keep = keep_function;
}
object sub make() {
    return new Argument();
}
sub finish() {
    throw_thread_resource_exceptions();
}
";

#! the handler of a resource that only holds its argument
sub hold(auto arg) {
}

#! sets a resource that holds the given object until it is cleaned up
sub keep_object(object o) {
    # a closure of its own each time: a function that is set already is not set again
    set_thread_resource(sub (auto arg) { hold(arg); }, o);
}

#! the handler of a resource of the main Program that takes another one
sub host_takes_resource() {
    try {
        set_thread_resource(\host_cleanup(), "host");
        stderr.printf("+host resource set\n");
    } catch (hash<ExceptionInfo> ex) {
        stderr.printf("+host resource refused: %s\n", ex.err);
    }
}

#! holds the child Program of the case "thread-end" until the thread has ended
our *Program kept;

#! holds the sandboxes of the case "twelve-sandbox-ceiling" alive until the thread that renews through them has ended,
#! so that their objects' destructors can run while that thread's resources are released
our list<Program> held_sandboxes;

#! creates the child Program
Program sub make() {
    Program p(PO_NEW_STYLE);
    p.parse(ChildCode, "child");
    return p;
}

#! a second host Program whose keep function holds its argument: a store this Program makes while a sandbox
#! governs the call is counted for the pair (sandbox, this Program), a different owner from the main Program
const SecondHostCode = "
sub hold(auto a) {}
sub keep2(object o) {
    set_thread_resource(sub (auto a) { hold(a); }, o);
}
auto sub keeper() {
    return \\keep2();
}
";

#! a sandbox whose object renews through one host (keep -> pair (S, main)) until that pair's OWNER_PASSES are
#! used up, then makes ONE store through a SECOND host (keep2 -> pair (S, h2)); the second pair is fresh and
#! must be allowed.  M94 drops the host from the pair key, collapsing both pairs to {S}, and then refuses the
#! second store: the case that proves the pair key is a real composite of sandbox AND host (decision 1360 pt 3)
const SecondHostArgumentCode = "
our bool refused = False;
our int stores = 0;
our auto keep;
our auto keep2;
class Held {}
class Argument {
    destructor() {
        if (refused) {
            return;
        }
        Argument next();
        try {
            keep(next);
            ++stores;
        } catch (hash<ExceptionInfo> ex) {
            refused = True;
            stderr.printf(\"+host1 refused after %d passes: %s\\n\", stores, ex.err);
            # one store through the SECOND host, governed by this sandbox: a fresh pair (S, h2)
            try {
                keep2(new Held());
                stderr.printf(\"+host2 stored\\n\");
            } catch (hash<ExceptionInfo> ex2) {
                stderr.printf(\"+host2 refused: %s\\n\", ex2.err);
            }
        }
    }
}
sub init2(auto keep_function, auto keep2_function) {
    keep = keep_function;
    keep2 = keep2_function;
}
object sub make() {
    return new Argument();
}
sub finish() {
    throw_thread_resource_exceptions();
}
";

const Cases = {
    "thread-end": sub () {
        # the thread does not hold the last reference to the Program, so its end releases the child's resource
        kept = make();
        background sub () { kept.callFunction("arm", new HostObject()); }();
    },
    "thread-end-last-reference": sub () {
        # the thread's code starts when this thread has released its reference to the Program
        Counter go(1);
        {
            Program p = make();
            background sub (Program child) {
                go.waitForZero();
                child.callFunction("arm", new HostObject());
            }(p);
        }
        go.dec();
    },
    "deletion": sub () {
        Program p = make();
        p.callFunction("arm", new HostObject());
        try {
            delete p;
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("+delete: %s\n", ex.err);
        }
        # the resource of the main Program set during the deletion is the main thread's: it is released here
        throw_thread_resource_exceptions();
    },
    "governed-release": sub () {
        Program host(PO_NEW_STYLE);
        host.parse(HostCode, "host");
        Program governed(PO_NEW_STYLE);
        governed.setSandboxManager(new SandboxManager());
        governed.parse(GovernedCode, "governed");
        # the object of the host Program is made in this thread: the ending thread never enters that Program before
        governed.callFunction("set_host", host.callFunction("make"));
        Queue events();
        governed.subscribeThreadEvents(events);
        # the thread is the governed Program's: its FINISHED event comes when its values have been released
        governed.callFunction("start");
        while (events.get().event != "FINISHED") {
        }
    },
    "argument-release": sub () {
        Program governed(PO_NEW_STYLE);
        governed.setSandboxManager(new SandboxManager());
        governed.parse(ArgumentCode, "governed");
        governed.callFunction("init", \keep_object());
        # below the mark: cleaned up when the objects of the other Program have been released
        set_thread_resource(\host_takes_resource());
        mark_thread_resources();
        # the main Program sets the resource, and the other Program runs the cleanup
        keep_object(governed.callFunction("make"));
        governed.callFunction("finish");
    },
    # two sandboxes, each holding an object whose destructor renews through the SAME main (host) function
    # keep_object: each must get its OWN pair cap (S1, main) and (S2, main), and the main's own one-shot
    # resource (host_takes_resource, set with no sandbox on the stack) is still set -- a sandbox renewing
    # through a host must not spend the host's own passes, and two sandboxes through one host must not draw
    # from each other (qore#9751 decision 1360 point 3)
    "two-sandbox-host-share": sub () {
        Program s1(PO_NEW_STYLE);
        s1.setSandboxManager(new SandboxManager());
        s1.parse(ArgumentCode, "s1");
        s1.callFunction("init", \keep_object());
        Program s2(PO_NEW_STYLE);
        s2.setSandboxManager(new SandboxManager());
        s2.parse(ArgumentCode, "s2");
        s2.callFunction("init", \keep_object());
        # set with no sandbox on the stack: counted for the main Program's own key, not any pair
        set_thread_resource(\host_takes_resource());
        mark_thread_resources();
        keep_object(s1.callFunction("make"));
        keep_object(s2.callFunction("make"));
        throw_thread_resource_exceptions();
    },
    # twelve sandboxes renewing IN SEQUENCE in ONE release at a THREAD END (not throw_thread_resource_exceptions(), an
    # RB_LOOP bound where the ceiling does not exist: the old form could not exercise the ceiling it named).  Each
    # sandbox's object is a resource of its OWN mark, so the marks release one after another and each renews ~100 passes
    # through the SAME host function keep_object before its pair's cap is reached -- ~1200 passes in sequence, past the
    # ceiling (RELEASE_PASS_CEILING, 1024).  (On one shared mark ThreadResourceList::purge() would take all twelve in a
    # single pass and they would renew side-by-side in ~100 passes, never near the ceiling.)  The twelve pairs
    # (S0,main)..(S11,main) are twelve DISTINCT owners, each a NEW owner only once, so together they advance the
    # new-owner ceiling by at most twelve -- far below it -- and the main's one-shot resource host_takes_resource,
    # released last, still succeeds.  A legal teardown of a fixed set of reused sandboxes is not cut short by the
    # ceiling even when its passes sum past 1024: an owner already counted keeps its own per-owner caps and is never
    # refused by it (qore#9751, invariant 2).  The sandboxes are held in a global so that their objects' destructors
    # can run while the thread's resources are released
    "twelve-sandbox-ceiling": sub () {
        background sub () {
            # the host's own one-shot resource is set below all marks, so it is released last (after the sandboxes)
            set_thread_resource(\host_takes_resource());
            for (int i = 0; i < 12; ++i) {
                Program s(PO_NEW_STYLE);
                s.setSandboxManager(new SandboxManager());
                s.parse(ArgumentCode, sprintf("s%d", i));
                s.callFunction("init", \keep_object());
                # each sandbox gets its OWN mark (see above): the marks then release one after another, ~100 passes each
                mark_thread_resources();
                keep_object(s.callFunction("make"));
                held_sandboxes += s;
            }
            # the thread ends here: its resources are released in a RB_THREAD_END bound, where the ceiling exists
        }();
    },
    # ONE sandbox renewing through the main host (pair (S, main)) until that pair's 100 passes are used, then
    # ONE store through a SECOND host Program (pair (S, h2)): the second pair is fresh and must be allowed.
    # Under M94 (the host dropped from the pair key) both collapse to {S} and the second store is refused --
    # the minimal case that the pair key is a real composite of sandbox AND host (qore#9751 decision 1360 pt 3)
    "one-sandbox-two-hosts": sub () {
        Program h2(PO_NEW_STYLE);
        h2.parse(SecondHostCode, "h2");
        Program s(PO_NEW_STYLE);
        s.setSandboxManager(new SandboxManager());
        s.parse(SecondHostArgumentCode, "s");
        # keep = the main Program's keep_object (pair (S, main)); keep2 = h2's keeper (pair (S, h2))
        s.callFunction("init2", \keep_object(), h2.callFunction("keeper"));
        mark_thread_resources();
        keep_object(s.callFunction("make"));
        throw_thread_resource_exceptions();
    },
    "thread-pool": sub () {
        Program p = make();
        # one worker: the second task runs on the thread of the first, after the release of its data
        ThreadPool pool(1, 1, 1, 60s);
        pool.submit(sub () { p.callFunction("arm_data", new HostObject()); });
        pool.submit(sub () { stderr.printf("+next task: %s\n", exists get_thread_data("host") ? "data" : "none"); });
        pool.stopWait();
    },
};

string name = shift ARGV;
Cases{name}();
stdout.print("end\n");
