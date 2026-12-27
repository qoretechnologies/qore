#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a weak assignment whose source is a local variable that a block exit handler uses, in a function with many handlers
# and locals (qore#9917), called often enough that the default thresholds make it native code; the output must be that
# of the AST interpreter.  The argument is the number of calls
%modern
%allow-weak-references
%disable-all-warnings
our int cnt = 0;
int calls = (ARGV[0] ?? "60000").toInt();
sub thr(int x) {
    if (x) {
        throw "ERR", "x";
    }
}
hash<auto> sub mk(int i) {
    return {"a": i};
}
sub t(int x) {
    int d0 = 0;
    int d1 = 1;
    int d2 = 2;
    int d3 = 3;
    int d4 = 4;
    int d5 = 5;
    int d6 = 6;
    int d7 = 7;
    int d8 = 8;
    int d9 = 9;
    int d10 = 10;
    int d11 = 11;
    int d12 = 12;
    int d13 = 13;
    int d14 = 14;
    int d15 = 15;
    int d16 = 16;
    int d17 = 17;
    int d18 = 18;
    int d19 = 19;
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    try {
        on_exit o = mk(2);
        on_error w.b = 1;
        on_error d0 += 1;
        on_error d1 += 1;
        on_error d2 += 1;
        on_error d3 += 1;
        on_error d4 += 1;
        on_error d5 += 1;
        on_error d6 += 1;
        on_error d7 += 1;
        on_error d8 += 1;
        on_error d9 += 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
        if (cnt > calls - 2) printf("caught %s\n", ex.err);
    }
    if (++cnt > calls - 2) printf("%y %y %d\n", o, w, d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9 + d10 + d11
        + d12 + d13 + d14 + d15 + d16 + d17 + d18 + d19);
}
for (int i = 0; i < calls; ++i) { t(i % 997 ? 0 : 5); }
t(5);
printf("calls: %d\n", cnt);
