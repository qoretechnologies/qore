#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Exercise a function entered under a debugger and an IR frame running when it attaches (#5825).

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
    private { int shared_events = 0; }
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
        if (ex.err == "SAME" && ++shared_events < 3) {
            return;
        }
        if (ex.err != "ORIGINAL" && line >= Lines[0] && line <= Lines[1]) {
            dismiss = True;
        }
    }
    onExit(ProgramControl pgm, int sid, reference result, reference rs, reference rts) {
    }
}


our string trace = "";
our int increments = 0;
our int bodies = 0;

class Local {
    string text() {
        return "temp";
    }
    destructor() {
        trace += "D";
    }
}
class FailingIterator inherits AbstractIterator {
    private {
        int index = 0;
        bool bad_value;
    }
    constructor(bool bad_value) { self.bad_value = bad_value; }
    bool next() {
        if (++index == 2 && !bad_value) {
            throw "ITERATOR-NEXT";
        }
        return index <= 2;
    }
    bool valid() { return index <= 2; }
    auto getValue() { return index == 1 ? 1 : "invalid"; }
    destructor() { trace += "d"; }
}
Queue attach();
Queue attached();
Queue done();

int sub increment(int i) {
    ++increments;
    return i + 1;
}
string sub fail() {
    throw "T";
}

*string sub run_cases(auto invalid_element, auto iso) {
    if (ARGV[0] == "late") {
        attach.push(1);
        attached.get();
    }
    # cases: begin
    # Dismissing a condition skips both branches. A failed relational case skips the switch.
    try {
        if (fail()) {
            trace += "then";
        } else {
            trace += "else";
        }
        trace += "I";
        # The third event belongs to the outer if, even when the statements share a line.
        if (iso) { if (iso) { throw "SAME"; } trace += "inner"; }
        trace += "o";
        switch (iso) {
            case < "€":
                trace += "case";
                break;
            default:
                trace += "default";
        }
        trace += "S";
        switch (bodies) {
            case 0:
                trace += "w";
                throw "SWITCH";
            case 1:
                trace += "z";
        }
        list<int> ints = (1, invalid_element);
        trace += "L";
        foreach int n in ((1, 2)) {
            foreach int v in (new FailingIterator(n == 2)) {
                trace += v;
            }
            trace += sprintf(":%d", $#);
        }
        trace += "F";
    } catch (hash<ExceptionInfo> ex) {
        trace += "caught:" + ex.err;
    }
    # Bound the number of body executions independently of the increment under test.
    for (int i = 0; i < 3 && bodies < 5; i = increment(i)) {
        ++bodies;
        trace += i;
        {
            Local l();
            on_exit trace += "X";
            throw "T";
        }
        trace += "s";
    }
    try {
        try {
            throw "ORIGINAL";
        } catch (hash<ExceptionInfo> ex) {
            {
                Local l();
                trace += "[" + (new Local()).text() + fail();
            }
            trace += ex.err;
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        trace += "/" + ex.err;
    }
    try {
        throw "ORIGINAL";
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err == "ORIGINAL") {
            rethrow "REPLACED", "dismissed rethrow";
        }
        trace += "r";
    }
    if (bodies) {
        return fail();
    }
    trace += "after-return";
    # cases: end
    return "end";
}
Dismisser d();
ProgramControl pc = ProgramControl::getProgram();
background sub () {
    if (ARGV[0] == "late") {
        attach.get();
    }
    d.addProgram(pc);
    on_exit d.removeProgram(pc);
    attached.push(1);
    done.get();
}();
if (ARGV[0] != "late") {
    attached.get();
}
try {
    code run = \run_cases();
    auto rv = run("invalid", convert_encoding("abc", "ISO-8859-1"));
    printf("rv=%y trace=%s increments=%d bodies=%d\n", rv, trace, increments, bodies);
} catch (hash<ExceptionInfo> ex) {
    printf("exception=%s trace=%s\n", ex.err, trace);
}
done.push(1);
