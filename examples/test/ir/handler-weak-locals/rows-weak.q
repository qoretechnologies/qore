#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# weak (:=) and opaque (@=) assignments to a local in block exit handlers and in their function (qore#9848);
# handler-weak-locals.qtest runs it in every execution mode, where its output must be that of the AST interpreter; the
# argument is the number of rounds

%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings

class O {
    public { string n; }
    constructor(string n1) { n = n1; }
    destructor() { printf("  ~%s\n", n); }
}
sub thr(int x) { if (x) { throw "ERR", "x"; } }

# assigned in a handler, read by the function
sub hash_by_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w; try { on_error w := o; thr(x); } catch () { } o.a = 9; printf("hash_by_handler %y %y\n", o, w); }
sub list_by_handler(int x) { list<auto> o = (1, 2); list<auto> w; try { on_error w := o; thr(x); } catch () { } o[0] = 9; printf("list_by_handler %y %y\n", o, w); }
sub auto_by_handler(int x) { hash<auto> o = {"a": 1}; auto w; try { on_error w := o; thr(x); } catch () { } o.a = 9; printf("auto_by_handler %y %y\n", o, w); }
sub changed_by_function(int x) { hash<auto> o = {"a": 1}; hash<auto> w; try { on_error w := o; thr(x); } catch () { } w.c = 3; printf("changed_by_function %y %y\n", o, w); }
sub object_by_handler(int x) { O o("obj"); auto w; try { on_error w := o; thr(x); } catch () { } string n = x ? w.n : "none"; o = new O("other"); printf("object_by_handler %s\n", n); }
sub optional_object(int x) { O o("opt"); *O w; try { on_error w := o; thr(x); } catch () { } string n = w.n ?? "none"; o = new O("other"); printf("optional_object %s\n", n); }
sub at_normal_exit(int x) { hash<auto> o = {"a": 1}; hash<auto> w; { on_exit w := o; on_error printf("not run\n"); } o.a = 9; printf("at_normal_exit %y %y\n", o, w); }

# assigned by the function, read and changed by handlers
sub read_by_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w; w := o; o.b = 2; on_exit printf("read_by_handler %y %y\n", o, w); thr(x); }
sub changed_by_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w = {"own": 1}; try { w := o; on_exit { w.last = 1; printf("changed_by_handler %y %y\n", o, w); } on_error { w.e = 1; o.oe = 1; } thr(x); } catch () { } printf("changed_by_handler end %y %y\n", o, w); }
sub object_read_by_handler(int x) { O o("held"); auto w; w := o; on_exit printf("object_read_by_handler %s\n", w.n); thr(x); }

# assigned by one handler, read and changed by another
sub handler_to_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w = {"own": 1}; try { on_exit { w.last = 1; printf("handler_to_handler %y %y\n", o, w); } on_error w := o; thr(x); } catch () { } printf("handler_to_handler end %y %y\n", o, w); }
sub three_handlers(int x) { hash<auto> o = {"a": 1}; hash<auto> w = {"own": 1}; try { on_exit { w.last = 1; printf("three_handlers %y %y\n", o, w); } on_error { w.e = 1; o.oe = 1; } on_error w := o; thr(x); } catch () { } printf("three_handlers end %y %y\n", o, w); }
sub source_changed(int x) { hash<auto> o = {"a": 1}; hash<auto> w; try { on_exit { o.last = 1; printf("source_changed %y %y\n", o, w); } on_error w := o; thr(x); } catch () { } printf("source_changed end %y %y\n", o, w); }
sub nested_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w; try { on_error { on_exit w := o; o.n = 1; } thr(x); } catch () { } o.a = 9; printf("nested_handler %y %y\n", o, w); }

# opaque assignments, loops and a local of the handler itself
sub opaque(int x) { hash<auto> o = {"a": 1}; hash<auto> w; try { on_error w @= o; thr(x); } catch () { } o.a = 9; printf("opaque %y %y\n", o, w); }
sub loop(int x) { hash<auto> o = {"a": 0}; hash<auto> w; for (int i = 0; i < 3; ++i) { try { on_error w := o; thr(x); } catch () { } o.a += 1; } printf("loop %y %y\n", o, w); }
sub own_local(int x) { hash<auto> o = {"a": 1}; on_exit { hash<auto> w; w := o; o.a = 9; printf("own_local %y %y\n", o, w); } thr(x); }
sub body_and_handler(int x) { hash<auto> o = {"a": 1}; hash<auto> w = {"own": 0}; string s = sprintf("%y", w); for (int i = 1; i < 3; ++i) { try { on_error w := o; thr(x); } catch () { } o.a += 1; s += sprintf(" %y", w); w = {"own": i}; s += sprintf(" %y", w); } o.a = 9; printf("body_and_handler %s %y %y\n", s, o, w); }
sub foreach_weak(int x) { hash<auto> o = {"a": 1}; hash<auto> w; w := o; list<auto> l = (w, {"a": 2}); foreach auto e in (l) { on_exit printf("foreach_weak %y\n", e); o.a += 5; } thr(x); }

list<code> tests = (
    \hash_by_handler(), \list_by_handler(), \auto_by_handler(), \changed_by_function(), \object_by_handler(),
    \optional_object(), \at_normal_exit(), \read_by_handler(), \changed_by_handler(), \object_read_by_handler(),
    \handler_to_handler(), \three_handlers(), \source_changed(), \nested_handler(), \opaque(), \loop(), \own_local(),
    \foreach_weak(), \body_and_handler(),
);
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach int x in (0, 5) {
        foreach code c in (tests) {
            try {
                c(x);
            } catch (hash<ExceptionInfo> ex) {
                printf("%d(%d): %s%s\n", $#, x, ex.err, ex.next ? " and " + ex.next.err : "");
            }
        }
    }
}
