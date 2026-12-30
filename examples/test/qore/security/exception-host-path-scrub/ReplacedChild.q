#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the child of exception-host-path-scrub.qtest whose host replaces an object in a hash that a weak reference designates
# while the exception that has the hash is converted for restricted code: the copy made for that code then has the last
# reference to the object, whose destructor raises an error when the copy is not given (qore#9181); args: <sandbox
# root> <host file>; prints a line "<mode>\t<way>\t<error>\t<type of the argument>\t<True: the converting thread
# released the object>" for each execution mode and way: "interrupt" (it ends the conversion of a long argument),
# "late interrupt" (it is seen when the argument has been converted) and "event" (an event for another Program, which
# gets no object).  The errors of the destructors are given on stderr

%modern
%no-child-restrictions
%allow-weak-references

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the time to wait for another thread before the test fails
const HangGuard = 60s;

#! the TID of the thread that ran a destructor
our Queue destructors();

class RaisesInDestructor {
    destructor() {
        destructors.push(gettid());
        throw "DESTRUCTOR-ERROR", "raised by the destructor";
    }
}

#! an error of the host with an object in a hash that a weak reference designates
class HostError {
    public {
        hash<auto!> arg;
        hash<auto!> weak = {};
        *SandboxManager sm;
        #! the TID of the thread that replaces the object
        Queue replacer();
    }

    constructor(list<string> paths, *SandboxManager sm) {
        self.sm = sm;
        hash<auto!> designated = {"o": NOTHING, "n": 1};
        arg = {"d": designated, "paths": paths};
        remove designated;
        weak.d := arg.d;
        weak.d.o = new RaisesInDestructor();
    }

    #! starts the thread that replaces the object when the copy of the hash has been made
    /** Called by the host outside of the sandbox, whose calls the debug functions refuse
    */
    startReplacing() {
%ifdef QoreDebug
        dbg_host_path_scrub_hold();
%endif
        background replace();
    }

    #! raises the error in a call of the sandbox
    raise() {
        throw "HOST-ERROR", "cannot open " + host_file, arg;
    }

    private replace() {
        bool held;
%ifdef QoreDebug
        held = dbg_host_path_scrub_wait_held();
        on_exit dbg_host_path_scrub_release();
%endif
        if (held) {
            weak.d.o = NOTHING;
            if (sm) {
                sm.requestInterrupt();
            }
        }
        replacer.push(gettid());
    }

    #! returns True if the object was released by the thread that converted the exception
    bool releasedByCopy() {
        int tid = replacer.get(HangGuard);
        return destructors.get(HangGuard) != tid;
    }
}

our string root = ARGV[0];
our string host_file = ARGV[1];
our HostError host_error;

sub host_raise() {
    host_error.raise();
}

Program sub restricted(SandboxManager sm, ExecMode mode, string source) {
    sm.setFilesystemSandboxRoot(root);
    Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
    p.setSandboxManager(sm);
    p.setExecMode(mode);
    p.importFunction("host_raise");
    p.parse(source, "borrower");
    return p;
}

foreach hash<auto> m in (Modes.pairIterator()) {
    # the limits are looked at after each 256 units of work, one for a value and one for 64 bytes of text: a list of
    # many paths is ended by that, while one long text is the last work, after which the limits are looked at at the end
    foreach hash<auto> way in ({"name": "interrupt", "paths": (map host_file, xrange(1000))},
            {"name": "late interrupt", "paths": (strmul("x", 65536) + " " + host_file,)}) {
        SandboxManager sm();
        Program p = restricted(sm, m.value, "%modern
our *string err;
sub go() {
    try {
        host_raise();
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
}
*string sub get_err() { return remove err; }");
        host_error = new HostError(way.paths, sm);
        host_error.startReplacing();
        try {
            p.callFunction("go");
        } catch (hash<ExceptionInfo> ex) {
            # the interrupt
        }
        # after the replacement, and so after the request of the interrupt
        bool released = host_error.releasedByCopy();
        sm.clearInterrupt();
        printf("%s\t%s\t%s\tn/a\t%y\n", m.key, way.name, p.callFunction("get_err") ?? "none", released);
    }
    {
        SandboxManager sm();
        Program p = restricted(sm, m.value, "%modern
sub go() { background host_raise(); }");
        SandboxManager receiver_sm();
        Program receiver = restricted(receiver_sm, m.value, "%modern
nothing sub subscribe(Program p, Queue q) {
    p.subscribeThreadEvents(q, <ProgramThreadEventOptions>{'events': PTE_FINISHED});
}");
        Queue q();
        receiver.callFunction("subscribe", p, q);
        host_error = new HostError((host_file,));
        host_error.startReplacing();
        p.callFunction("go");
        hash<auto> error = q.get(HangGuard).error;
        printf("%s\tevent\t%s\t%s\t%y\n", m.key, error.err, error.arg.type(), host_error.releasedByCopy());
    }
}
