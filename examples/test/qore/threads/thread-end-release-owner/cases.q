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
            stderr.printf(\"+host data saved\\n\");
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

#! creates the child Program
Program sub make() {
    Program p(PO_NEW_STYLE);
    p.parse(ChildCode, "child");
    return p;
}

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
