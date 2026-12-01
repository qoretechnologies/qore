#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of debugger-dismiss-operations.qtest: a debugger that attaches while a function runs dismisses the
# exception events of comparisons and member reads raised in try blocks; the function continues after each statement
# as the AST interpreter does (qore#6626, qore#7904)

%modern
%allow-debugger

#! the lines of the statements whose exception events are dismissed: those between the markers in run_cases()
const Lines = get_case_lines();

#! returns the first and the last line of the cases, between the markers of run_cases()
list<int> sub get_case_lines() {
    list<string> src = ReadOnlyFile::readTextFile(get_script_path()).split("\n");
    int first = -1;
    int last = -1;
    foreach string line in (src) {
        if (line =~ /# cases: begin$/) {
            first = $# + 2;
        } else if (line =~ /# cases: end$/) {
            last = $#;
        }
    }
    return (first, last);
}

#! dismisses the exception events of the statements of run_cases()
class Dismisser inherits DebugProgram {
    onAttach(ProgramControl pgm, reference rs, reference rts) {
        rs = DebugRun;
    }
    onDetach(ProgramControl pgm, reference rs, reference rts) {
    }
    onStep(ProgramControl pgm, int bid, *int sid, *int bkid, reference flow, reference rs, reference rts) {
    }
    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) {
    }
    onFunctionExit(ProgramControl pgm, int sid, reference result, reference rs, reference rts) {
    }
    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
        hash<auto> i = pgm.getStatementIdInfo(sid);
        int line = i.start_line + i.offset;
        if (line >= Lines[0] && line <= Lines[1]) {
            dismiss = True;
        }
    }
    onExit(ProgramControl pgm, int sid, reference result, reference rs, reference rts) {
    }
}

hashdecl T {
    int e = 1;
}

#! a class whose undeclared members are read through a memberGate() that throws
class G {
    memberGate(string k) {
        throw "GATE", k;
    }
}

Queue attach();
Queue attached();
Queue done();

our string out = "";

#! runs the statements after the debugger attached: the frame runs its code since before, in every execution mode;
#! each case runs twice, so that a value of the first execution of a statement is there for the second
*string sub run_cases(string a1, auto iso, auto euro, auto nan, auto h, auto g) {
    attach.push(1);
    attached.get();
    string s = "";
    for (int i = 0; i < 2; ++i) {
        # cases: begin
        # a comparison that raises an encoding conversion error
        try {
            bool v = iso == euro;
            s += "|eq:" + v;
        } catch (hash<ExceptionInfo> ex) {
            s += "|eq:C";
        }
        try {
            bool v = iso < euro;
            s += "|lt:" + v;
        } catch (hash<ExceptionInfo> ex) {
            s += "|lt:C";
        }
        # a spaceship comparison of a NaN
        try {
            int v = nan <=> 1;
            s += "|cmp:" + v;
        } catch (hash<ExceptionInfo> ex) {
            s += "|cmp:C";
        }
        # a hard comparison of containers of strings that cannot be converted to each other's encoding, which does not
        # raise (a control: a hard comparison raises only in a plugin value's equality operation)
        try {
            bool v = (iso,) === (euro,);
            s += "|hard:" + v;
        } catch (hash<ExceptionInfo> ex) {
            s += "|hard:C";
        }
        # a member read: an unknown member of a hashdecl, and a member read through a memberGate() that throws
        try {
            auto v = h.nokey;
            s += sprintf("|key:%y", v);
        } catch (hash<ExceptionInfo> ex) {
            s += "|key:C";
        }
        try {
            auto v = g.m;
            s += sprintf("|gate:%y", v);
        } catch (hash<ExceptionInfo> ex) {
            s += "|gate:C";
        }
        # the comparison is in a condition: the statement of the if is left, with its block
        try {
            if (iso == euro) {
                s += "|if:T";
            }
            s += "|if:after";
        } catch (hash<ExceptionInfo> ex) {
            s += "|if:C";
        }
        # cases: end
        s += "\n";
    }
    out = s;
    return "end";
}

Dismisser d();
ProgramControl pc = ProgramControl::getProgram();
background sub () {
    attach.get();
    d.addProgram(pc);
    on_exit d.removeProgram(pc);
    attached.push(1);
    done.get();
}();
try {
    # called through a call reference, so that the function's frame runs its IR in the jit and tiered modes too: such
    # a call runs a function on the IR tier and compiles it when it returns (see ExecModeHarness)
    code run = \run_cases();
    *string rv = run("ARG1", convert_encoding("abc", "ISO-8859-1"), "€uro", @nan@, <T>{}, new G());
    print(out);
    printf("rv: %y\n", rv);
} catch (hash<ExceptionInfo> ex) {
    printf("EXC %s: %s\n", ex.err, ex.desc);
}
done.push(1);
