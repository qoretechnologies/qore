#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the value of map over a variable assigned to a variable of another type, which is an error when the code runs, as the
# map has no declared type; map-one-value-uses.qtest runs it in every mode except in an executable

%modern
%disable-all-warnings

auto sub int_from_float(float f) {
    int q = (map $1, f);
    return q;
}

auto sub int_from_bool(bool f) {
    int q = (map $1, f);
    return q;
}

auto sub bool_from_int(int b) {
    bool q = (map $1, b);
    return q;
}

for (int r = 0; r < (ARGV[0] ?? "1").toInt(); ++r) {
    foreach list<auto> i in ((("int_from_float", 3.5), ("int_from_bool", True), ("bool_from_int", 1766550000000000))) {
        string s;
        try {
            s = sprintf("%y", call_function(i[0], i[1]));
        } catch (hash<ExceptionInfo> ex) {
            s = ex.err;
        }
        printf("%s: %s\n", i[0], s);
    }
}
