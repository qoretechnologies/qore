#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A debugger attached to the Program while a loop calls closures (qore#5578 A2): in a program compiled with qcc, the
# calls made before it attached take the closures' call-reference entries, and every call made after it attached must
# give the debugger the closure's entry, as the AST interpreter does; the loop's frame keeps running.
#
# With the argument "report" (debug builds), it also prints how many calls took a call-reference entry after the
# debugger attached (dbg_function_reference_native_calls()), which must be none.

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

bool report = ARGV[0] == "report";

code<int(int)> sub make_step(int k) {
    return int sub (int x) { return x + k; };
}

code<int(int)> plain = int sub (int x) { return x + 1; };

int sub run_loop(code f, code g, int n, int k, *Queue ready, *Queue go) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        if (i == k) {
            ready.push(True);
            go.get();
        }
        sum += f(i) + g(i);
    }
    return sum;
}

int sub native_calls() {
    return (Option::HAVE_LIBRARY_DEBUGGING && report) ? call_function("dbg_function_reference_native_calls") : 0;
}

# the warm-up makes the calls through the closures' entries in a program compiled with qcc
int warm_before = native_calls();
int warm = run_loop(make_step(2), plain, 500, -1);
int warm_native = native_calls() - warm_before;

EntryRecorder dbg();
ProgramControl pc = ProgramControl::getProgram();
Queue ready();
Queue go();
Queue result();
code<int(int)> step = make_step(3);
background result.push(run_loop(step, plain, 100, 40, ready, go));
# the loop has made 40 calls of each closure, and waits
ready.get();
dbg.addProgram(pc);
int before = native_calls();
go.push(True);
int r = result.get();
int after = native_calls();
dbg.removeProgram(pc);
printf("warm %d result %d entries after attach %d\n", warm, r, dbg.entries);
if (report) {
    printf("entries before attach: %s\n", warm_native ? "yes" : "no");
    printf("entries after attach: %d\n", after - before);
}
