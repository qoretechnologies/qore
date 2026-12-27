#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# weak assignments (:=) in the block exit handlers of code in a Program object whose parse options allow them
# (qore#9848); handler-weak-locals.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of calls of each function

%modern
%allow-weak-references

Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_ALLOW_WEAK_REFERENCES);
p.parse("
# assigned by one handler, and used by two others that change it and its source
string sub three(int i) {
    string r = '';
    hash<auto> o = {'a': i};
    hash<auto> w = {'own': 1};
    try {
        on_exit { w.last = 1; r += sprintf('%y %y', o, w); }
        on_error { w.e = 1; o.oe = 1; }
        on_error { w := o; }
        throw 'E';
    } catch (hash<ExceptionInfo> ex) { }
    return r + sprintf(' %y %y', o, w);
}
# the handlers make other values between the changes
string sub values(int i) {
    int r = 0;
    hash<auto!> o = {'a': i, 'b': 'some text ' + i, 'c': (1, 2, 3)};
    hash<auto!> w = {'own': 1};
    list<auto!> keep = ();
    try {
        on_exit {
            for (int j = 0; j < 20; ++j) { push keep, {'x': 'text ' + j, 'y': (j, j + 1)}; }
            w.last = 'last text ' + i;
            r += w.size();
        }
        on_error {
            for (int j = 0; j < 20; ++j) { push keep, 'another text ' + j; }
            w.e = 'text of the handler ' + i;
            o.oe = 1;
        }
        on_error { w := o; }
        throw 'E';
    } catch (hash<ExceptionInfo> ex) { }
    return sprintf('%d %y %y %d', r, o, w, keep.size());
}
# a list
string sub items(int i) {
    list<auto!> o = (i, 2);
    list<auto!> w = ();
    try {
        on_exit { push w, 'last'; }
        on_error { o[0] = 9; push w, 'e'; }
        on_error { w := o; }
        throw 'E';
    } catch (hash<ExceptionInfo> ex) { }
    return sprintf('%y %y', o, w);
}
# the last result, and the number of different results of the calls with the same argument
string sub run(string name, int n) {
    hash<auto> seen = {};
    string s = '';
    for (int i = 0; i < n; ++i) {
        s = call_function(name, 7);
        seen{s} = True;
    }
    return sprintf('%s: %d result(s), last %s', name, seen.size(), s);
}
", "weak");

int n = (ARGV[0] ?? "1").toInt() * 50;
foreach string name in ("three", "values", "items") {
    printf("%s\n", p.callFunction("run", name, n));
}
