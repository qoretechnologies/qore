# -*- mode: qore; indent-tabs-mode: nil -*-
# run by BackgroundCallingProgram.qc: the events of a debugger for threads that background starts, and for handlers
# (qore#9827)

%modern
%allow-debugger
%no-child-restrictions
# the events that a debugger gets for threads started with background and for handlers: steps, function entries and exits,
# exceptions, exits, thread starts and ends, and a breakpoint; one block for each form of a start, by thread
class D inherits DebugProgram {
    public {
        Mutex m();
        hash<string, list<string>> ev = {};
        #! run without steps, only with the breakpoint
        bool quiet = False;
    }
    add(string what, ProgramControl p, *int sid) {
        *int line = sid ? p.getStatementIdInfo(sid).start_line : NOTHING;
        AutoLock al(m);
        ev{gettid()} = (ev{gettid()} ?? ()) + (what + (line ? ":" + line : ""));
    }
    onAttach(ProgramControl p, reference rs, reference rts) { add("attach", p); rs = quiet ? DebugRun : DebugStep; }
    onDetach(ProgramControl p, reference rs, reference rts) { add("detach", p); }
    onStep(ProgramControl p, int bid, *int sid, *int bp, reference flow, reference rs, reference rts) {
        add(bp ? "breakpoint" : "step", p, sid ?? bid);
        rs = quiet ? DebugRun : DebugStep;
    }
    onFunctionEnter(ProgramControl p, int sid, reference rs, reference rts) { add("enter", p, sid); }
    onFunctionExit(ProgramControl p, int sid, reference rv, reference rs, reference rts) { add("leave", p, sid); }
    onException(ProgramControl p, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
        add("exception " + ex.err, p, sid);
    }
    onExit(ProgramControl p, int sid, reference rv, reference rs, reference rts) { add("exit", p, sid); }
}
const Source = "%modern
sub look(Queue r) {
    int x = 1;
    r.push(x);
}
nothing sub call(code<nothing()> c) {
    c();
}
class C {
    static s(Queue r) {
        look(r);
    }
    m(Queue r) {
        look(r);
    }
}
sub on_exit_form(Queue r) {
    on_exit look(r);
    int y = 2;
}
sub on_error_form(Queue r) {
    on_error look(r);
    throw \"E\";
}
sub catch_form(Queue r) {
    try {
        on_error_form(r);
    } catch () {
        int z = 3;
    }
}
Queue sub give(Queue r) {
    return r;
}
int sub start(int form, Queue r) {
    C o();
    code f = \\call();
    switch (form) {
        case 0: return background look(r);
        case 1: return background call(sub () { look(r); });
        case 2: return background C::s(r);
        case 3: return background o.m(r);
        case 4: return background sub () { look(r); }();
        case 5: return background f(sub () { look(r); });
        case 6: return background on_exit_form(r);
        case 7: return background catch_form(r);
        case 8: return background look(give(r));
        case 9: {
            catch_form(r);
            return 0;
        }
    }
    return -1;
}
";
sub main() {
    Program t(PO_NO_CHILD_PO_RESTRICTIONS | PO_ALLOW_DEBUGGER);
    t.parse(Source, "t");
    Queue r();
    code one = int sub (int form) {
        int tid = t.callFunction("start", form, r);
        r.get(20s);
        if (tid) {
            thread_join(tid);
        }
        return tid;
    };
    # calls before the debugger is attached
    for (int i = 0; i < 3; ++i) {
        map one($1), xrange(10);
    }
    foreach bool quiet in (False, True) {
        D d();
        d.quiet = quiet;
        *Breakpoint b;
        if (quiet) {
            # the statement "int x = 1;" of look()
            ProgramControl pc = t.getProgram();
            b = new Breakpoint();
            b.assignProgram(pc);
            b.assignStatement(pc.findStatementId("t", 3));
            b.setEnabled(True);
        }
        d.addProgram(t.getProgram());
        for (int form = 0; form < 10; ++form) {
            d.ev = {};
            int tid = one(form);
            printf("%s form %d thread: %s\n", quiet ? "run" : "steps", form, (d.ev{tid} ?? ("none",)).join(" "));
            printf("%s form %d starter: %s\n", quiet ? "run" : "steps", form, (d.ev{gettid()} ?? ("none",)).join(" "));
        }
        d.removeProgram(t.getProgram());
        d.waitForTerminationAndClear();
    }
}
main();
