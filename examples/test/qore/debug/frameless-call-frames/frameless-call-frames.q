#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Which call does a frame number of get_local_vars() and set_local_var_value() select?  Run in every execution mode, and
# compiled with qcc, by frameless-call-frames.qtest (qore#10307)

%modern
%allow-debugger
%no-child-restrictions

%include frameless-call-frames-code.q

const Cases = ("plain", "nested", "recursion", "method", "methods", "methodRecursion", "staticMethod", "closure",
    "builtinCall", "defaultValue", "closureDefault", "closureDefaultFrame", "closureDefaultCall",
    "closureNestedDefault", "closureForeignDefault");
const Frames = 9;
# enough calls for every call site to take its final path
const Rounds = 3;

#! the mark of each frame up to the first one that cannot be looked up; "." for a frame without one
string sub read_frames() {
    list<string> l = ();
    for (int i = 0; i < Frames; ++i) {
        try {
            hash<auto> h = get_local_vars(i);
            l += h.mark ? h.mark.value : ".";
        } catch (hash<ExceptionInfo> ex) {
            l += ex.err;
            break;
        }
    }
    return l.join(",");
}

#! sets the mark of a frame; the frames are one more than those of read_frames(), as a closure calls this function
string sub set_frame(int frame) {
    try {
        set_local_var_value(frame, "mark", "changed");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "set";
}

sub run(string title, code runner) {
    foreach string name in (Cases) {
        string line = "";
        for (int i = 0; i < Rounds; ++i) {
            line = runner(name, \read_frames());
        }
        printf("%s read %s: %s\n", title, name, line);
        for (int frame = 0; frame < 7; ++frame) {
            printf("%s set %d %s: %s\n", title, frame, name,
                runner(name, string sub () { return set_frame(frame); }));
        }
    }
}

#! a closure of this Program with a default value that looks up a frame, in a frame of its own
code sub get_foreign() {
    string base = "";
    return string sub (int n, string s = base + glook()) {
        return n ? s : "";
    };
}

set_foreign(get_foreign());
run("script", \run_case());

foreach bool allow in (False, True) {
    Program pgm(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
    if (!allow) {
        # the option of this Program is inherited otherwise
        pgm.disableParseOptions(PO_ALLOW_DEBUGGER);
    }
    pgm.parse("%modern\n" + File::readTextFile(ENV.FRAMELESS_CALLS_CODE), "calls");
    pgm.callFunction("set_foreign", get_foreign());
    run(allow ? "debugger" : "plain", string sub (string name, code look) {
        # for the closure of this Program
        set_look(look);
        return pgm.callFunction("run_case", name, look);
    });
}
