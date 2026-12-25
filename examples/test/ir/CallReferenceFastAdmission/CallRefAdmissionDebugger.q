#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A debugger attached to the Program while loops call a static method and a method of an object through references
# (qore#5725): the calls made before it attached take the fast path in the compiled execution modes, and every call
# made after it attached must give the debugger the method's entry, as the AST interpreter does.
#
# With the argument "report" (debug builds), it also prints how many calls took the fast path after the debugger
# attached (dbg_static_method_reference_fast_calls(), dbg_method_reference_fast_calls()), which must be none.

%modern
%allow-debugger

class EntryRecorder inherits DebugProgram {
    public {
        int entries = 0;
    }

    onAttach(ProgramControl pgm, reference rs, reference rts) {
        rs = DebugStep;
    }

    onDetach(ProgramControl pgm, reference rs, reference rts) {
    }

    onStep(ProgramControl pgm, int blk, *int sid, *int bid, reference flow, reference rs, reference rts) {
        rs = DebugStep;
    }

    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) {
        ++entries;
        rs = DebugStep;
    }

    onFunctionExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {
    }

    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
    }

    onExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {
    }
}

class C {
    static int sstep(int x) {
        return x + 1;
    }

    int step(int x) {
        return x + 1;
    }
}

bool report = ARGV[0] == "report";

int sub fast_calls(string kind) {
    # the report reads the counts of a debug build of the library
    if (report && Option::HAVE_LIBRARY_DEBUGGING) {
        string func = kind == "static" ? "dbg_static_method_reference_fast_calls"
            : "dbg_method_reference_fast_calls";
        # a counter that the library does not have counts nothing
        return exists_function(func) ? call_function(func) : 0;
    }
    return 0;
}

#! calls \a f \a n times; before call \a k, it waits for \a go; returns the sum of the values and the fast calls that
#! the calls from call \a k on made
hash<auto> sub run_loop(code f, int n, int k, string kind, *Queue ready, *Queue go) {
    int sum = 0;
    int before = 0;
    for (int i = 0; i < n; ++i) {
        if (i == k) {
            ready.push(True);
            go.get();
            before = fast_calls(kind);
        }
        sum += f(i);
    }
    return {"sum": sum, "fast": k >= 0 ? fast_calls(kind) - before : 0};
}

C o();
list<string> lines;
foreach string kind in (("static", "bound")) {
    code mk = kind == "static" ? code sub () { return \C::sstep(); } : code sub () { return \o.step(); };
    # the warm-up compiles the code in the compiled execution modes
    int warm_before = fast_calls(kind);
    int warm = run_loop(mk(), 500, -1, kind).sum;
    int warm_fast = fast_calls(kind) - warm_before;

    EntryRecorder dbg();
    ProgramControl pc = ProgramControl::getProgram();
    Queue ready();
    Queue go();
    Queue result();
    background result.push(run_loop(mk(), 100, 40, kind, ready, go));
    # the loop has made 40 calls, and waits
    ready.get();
    dbg.addProgram(pc);
    go.push(True);
    hash<auto> r = result.get();
    dbg.removeProgram(pc);
    # the thread of the loop can still be about to make a callback, which must not find a deleted object
    dbg.waitForTerminationAndClear();
    printf("%s warm %d result %d entries after attach %d\n", kind, warm, r.sum, dbg.entries);
    if (report) {
        push lines, sprintf("%s fast path before attach: %s", kind, warm_fast ? "yes" : "no");
        push lines, sprintf("%s fast calls after attach: %d", kind, r.fast);
    }
}
map printf("%s\n", $1), lines;
