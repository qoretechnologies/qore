#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# The events that a debugger gets for an exception that the handlers of a block raise when the block ends normally, with
# the handlers and destructors that run, one line per call. The argument is "run", "step" (the debugger steps through the
# code, and the exit events of the functions are printed too) or "dismiss" (it dismisses each event of the exception once).

%modern
%allow-debugger
%disable-all-warnings

our list<string> seen;

class Recorder inherits DebugProgram {
    public {
        #! the event to dismiss, from 1; 0: none
        int nth = 0;
        int events = 0;
        int state = ARGV[0] == "step" ? DebugStep : DebugRun;
    }

    onAttach(ProgramControl pgm, reference rs, reference rts) {
        rs = state;
    }
    onDetach(ProgramControl pgm, reference rs, reference rts) {
    }
    onStep(ProgramControl pgm, int blockStatementId, *int statementId, *int breakpointId, reference flow,
            reference rs, reference rts) {
        rs = state;
    }
    onFunctionEnter(ProgramControl pgm, int statementId, reference rs, reference rts) {
        rs = state;
    }
    onFunctionExit(ProgramControl pgm, int statementId, reference result, reference rs, reference rts) {
        event("exit", pgm.getStatementIdInfo(statementId));
        rs = state;
    }
    onException(ProgramControl pgm, int statementId, hash<auto> ex, reference dismiss, reference rs,
            reference rts) {
        rs = state;
        if (event(ex.err, pgm.getStatementIdInfo(statementId)) && ++events == nth) {
            dismiss = True;
        }
    }
    onExit(ProgramControl pgm, int statementId, reference result, reference rs, reference rts) {
    }

    #! records an event of the functions below
    private bool event(string name, hash<auto> info) {
        int line = info.start_line + info.offset;
        if (line < FirstLine || line > LastLine) {
            return False;
        }
        seen += name + "@" + line;
        return True;
    }
}

class D {
    private {
        string n;
        int p;
    }
    constructor(string n, int p = 0) {
        self.n = n;
        self.p = p;
    }
    destructor() {
        out("~" + n);
        thr(p, "D");
    }
}

sub out(string s) {
    seen += s;
}
sub thr(int p, string e = "T") {
    if (p) {
        throw e;
    }
}

const FirstLine = 86;
const LastLine = 183;

sub s1(int p) {
    on_exit out("outer");
    if (p) {
        on_error out("err");
        on_exit { throw "T"; }
        out("body");
    }
    out("after");
}
sub s2(int p) {
    on_exit { out("outer"); }
    on_exit {
        on_error { out("err"); }
        on_exit { thr(p); }
    }
    out("body");
}
sub s3(int p) {
    if (p) {
        on_exit { thr(p); }
        on_error { out("err"); }
    }
    on_exit { out("late"); }
    out("after");
}
sub s4(int p) {
    on_exit { out("1"); }
    while (p) {
        on_exit { out("2"); }
        if (p) {
            on_error { out("err"); }
            on_exit { thr(p); }
        }
        p = 0;
    }
    out("after");
}
sub l1(int p) {
    D a("a");
    on_exit { out("outer"); }
    if (p) {
        D b("b");
        on_error { out("err"); }
        on_exit { thr(p); }
    }
}
sub l2(int p) {
    D a("a");
    on_exit { out("outer"); }
    on_exit {
        D h("h");
        on_error { out("err"); }
        on_exit { thr(p); }
    }
}
sub c1(int p) {
    on_exit { out("outer"); thr(p); }
    if (p) {
        on_error { out("err"); thr(p); }
        on_exit { thr(p); }
    }
}
sub f1(int p) {
    on_exit { out("outer"); }
    foreach int i in (1, 2) {
        on_error { out("err"); }
        on_exit { thr(p); }
    }
    out("after");
}
sub t1(int p) {
    on_exit { out("outer"); }
    try {
        throw "X", "d", new D("x", p);
    } catch (hash<ExceptionInfo> ex) {
        out("catch");
    }
    on_exit { out("late"); }
    out("after");
}
sub g1(int p) {
    on_exit { out("g"); }
    s1(p);
    out("after g");
}
sub e1(int p) {
    on_exit { out("outer"); }
    try {
        if (p) {
            on_error { out("err"); }
            on_exit { thr(p); }
        }
        out("t");
    } catch (hash<ExceptionInfo> ex) {
        out("caught");
    }
    out("after");
}

Recorder r();
ProgramControl pc = ProgramControl::getProgram();
Counter cnt(1);
background sub () {
    on_exit cnt.dec();
    r.addProgram(pc);
    on_exit r.removeProgram(pc);
    foreach string fn in ("s1", "s2", "s3", "s4", "l1", "l2", "c1", "f1", "t1", "g1", "e1") {
        # its exception holds an object whose destructor raises another one after a dismissal
        if (ARGV[0] == "dismiss" && fn == "t1") {
            continue;
        }
        # a dismissed event: as many calls as the exception has events, and one more
        for (int nth = ARGV[0] == "dismiss" ? 1 : 0; True; ++nth) {
            seen = ();
            r.nth = nth;
            r.events = 0;
            string e = "";
            try {
                call_function(fn, 1);
            } catch (hash<ExceptionInfo> ex) {
                *hash<ExceptionInfo> x = ex;
                while (x) {
                    e += "!" + x.err;
                    x = x.next;
                }
            }
            printf("%s/%d: %s %s\n", fn, nth, seen.join(" "), e);
            if (!nth || r.events < nth || nth > 12) {
                break;
            }
        }
    }
}();
cnt.waitForZero();
