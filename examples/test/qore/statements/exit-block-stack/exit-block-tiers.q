#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by ExitBlockStack-3.qtest with several thresholds for the compilation: a function whose eight exit blocks exceed
# the stack limit changes from the interpreter to native code between two of its levels, or between two runs.  Prints
# what the exit block of the first function did in each of three runs: "b" for the call that it makes, "x" for the exit
# block of the function that it calls

%modern

our string log = "";

int sub deep(int n) {
    return deep(n + 1) + 1;
}

int sub id(int n) {
    return n;
}

int sub failing_levels(int n) {
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    return failing_levels(n + 1) + 1;
}

sub outer_cleanup() {
    on_exit {
        log += "x";
    }
    log += id(1) ? "b" : "-";
}

int sub first_level() {
    on_exit outer_cleanup();
    return failing_levels(0);
}

Counter done(1);
set_default_thread_stack_size(1048576);
background sub () {
    on_exit done.dec();
    for (int i = 0; i < 3; ++i) {
        log = "";
        try {
            first_level();
        } catch (hash<ExceptionInfo> ex) {
            printf("%s|%s\n", ex.err, log);
        }
    }
}();
done.waitForZero();
