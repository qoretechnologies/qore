#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls of code of a Program with PO_NO_THREAD_CONTROL in the expression of the background operator (qore#7087, qore#9827);
# each form is started several times, and prints for each start what the new thread did: "refused", or the value that it
# passed on.  A refused call ends its thread with an exception on stderr.

%modern
%no-child-restrictions

const Starts = 4;

#! the code of the restricted Program
const Restricted = "%modern
sub export_to(Program p) {
    map p.importFunction($1), (\"one\", \"add\", \"with_default\", \"with_rest\", \"in_turn\", \"overloaded\", \"soft\",
        \"none\", \"optional\", \"get_constant\", \"get_argument\", \"get_captured\", \"get_body\");
    p.importClass(\"Worker\");
}
string sub one(string d) { return \"f\" + d; }
int sub add(int i) { return i + 1; }
string sub with_default(string d, string e = \"x\") { return d + e; }
string sub with_rest(string d, ...) { return d + elements argv; }
synchronized string sub in_turn(string d) { return d; }
string sub overloaded(string d) { return d; }
string sub overloaded(int d) { return d.toString(); }
string sub soft(softstring d) { return d; }
string sub none() { return \"n\"; }
string sub optional(*string s) { return s ?? \"o\"; }
code sub get_constant() { return int sub () { return 7; }; }
code sub get_argument() { return int sub (int i) { return i + 7; }; }
code sub get_captured() {
    int k = 7;
    return int sub (int i) { return i + k; };
}
code sub get_body() {
    return string sub (int i) {
        string s = \"v\" + i;
        return s + (i > 0 ? \"p\" : \"n\");
    };
}
class Worker {
    public { string s; }
    constructor(string s) { self.s = s; }
    string m(string d) { return s + d; }
    static string st(string d) { return \"s\" + d; }
}
";

#! the code of the Program that imported the functions and the class of the restricted one
const Caller = "%modern
# the counter is decremented when the thread ends
sub dec_end(Counter end) { end.dec(); }
int sub mark(Counter end) {
    set_thread_resource(\\dec_end(), end);
    return 1;
}
sub pass_on(Queue q, int m, auto v) { q.push(v); }
string sub same(string s) { return s; }
sub t_function(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), one(\"a\")); }
sub t_no_argument(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), none()); }
sub t_temporary(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), one(same(\"a\") + \"b\")); }
sub t_operand(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), \"x\" + one(\"a\")); }
sub t_integer(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), add(1)); }
sub t_nested(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), same(one(\"a\"))); }
sub t_default(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), with_default(\"a\")); }
sub t_rest(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), with_rest(\"a\", 1, 2)); }
sub t_synchronized(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), in_turn(\"a\")); }
sub t_overloaded(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), overloaded(\"a\")); }
sub t_soft(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), soft(1)); }
sub t_reference(Queue q, Counter end, *Worker w) {
    code r = \\one();
    background pass_on(q, mark(end), r(\"a\"));
}
sub t_call_function(Queue q, Counter end, *Worker w) {
    background pass_on(q, mark(end), call_function(\"one\", \"a\"));
}
sub t_conditional(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), w ? one(\"a\") : \"no\"); }
sub t_map(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), (map one($1), (\"a\",))[0]); }
sub t_constructor(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), (new Worker(\"a\")).s); }
sub t_method(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), w.m(\"a\")); }
sub t_static(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), Worker::st(\"a\")); }
# the forms from here on call the code in this thread as well, which is not refused, before the new thread calls it
sub t_optional(Queue q, Counter end, *Worker w) {
    optional();
    background pass_on(q, mark(end), optional());
}
sub t_closure_constant(Queue q, Counter end, *Worker w) {
    code c = get_constant();
    c();
    background pass_on(q, mark(end), c());
}
sub t_closure_argument(Queue q, Counter end, *Worker w) {
    code c = get_argument();
    c(1);
    background pass_on(q, mark(end), c(1));
}
sub t_closure_captured(Queue q, Counter end, *Worker w) {
    code c = get_captured();
    c(1);
    background pass_on(q, mark(end), c(1));
}
sub t_closure_body(Queue q, Counter end, *Worker w) {
    code c = get_body();
    c(1);
    background pass_on(q, mark(end), c(1));
}
sub t_closure_map(Queue q, Counter end, *Worker w) {
    code c = get_argument();
    c(1);
    background pass_on(q, mark(end), (map c($1), (1, 2))[1]);
}
sub t_own_closure(Queue q, Counter end, *Worker w) {
    code c = int sub (int i) { return i + 7; };
    c(1);
    background pass_on(q, mark(end), c(1));
}
sub t_closure_through(Queue q, Counter end, *Worker w) {
    code c = get_argument();
    background pass_on(q, mark(end), call_through(c, 1));
}
int sub call_through(code c, int i) { return c(i); }
sub t_own_function(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), same(\"a\")); }
string sub through(string s) { return one(s); }
sub t_through(Queue q, Counter end, *Worker w) { background pass_on(q, mark(end), through(\"a\")); }
# the function has run in this thread before, so that it is native code in the new thread where the mode compiles it
sub t_through_again(Queue q, Counter end, *Worker w) {
    through(\"b\");
    through(\"c\");
    background pass_on(q, mark(end), through(\"a\"));
}
# a function that the expression calls makes the calls of the closure
int sub call_often(code c) {
    int rv;
    for (int i = 0; i < 20; ++i) {
        rv += c(i);
    }
    return rv;
}
sub t_closure_often(Queue q, Counter end, *Worker w) {
    code c = get_argument();
    call_often(c);
    background pass_on(q, mark(end), call_often(c));
}
sub t_none(Queue q, Counter end, *Worker w) {
    string v = one(\"a\");
    background pass_on(q, mark(end), v);
}
Worker sub get_worker() { return new Worker(\"o\"); }
";

const Forms = ("function", "no_argument", "temporary", "operand", "integer", "nested", "default", "rest", "synchronized",
    "overloaded", "soft", "reference", "call_function", "conditional", "map", "constructor", "method", "static",
    "optional", "closure_constant", "closure_argument", "closure_captured", "closure_body", "closure_map", "own_function",
    "through", "none", "own_closure", "closure_through", "through_again", "closure_often");

list<string> sub run(Program p, string form, auto arg) {
    list<string> rv;
    for (int i = 0; i < Starts; ++i) {
        Queue q();
        Counter end(1);
        p.callFunction("t_" + form, q, end, arg);
        if (end.waitForZero(120s)) {
            push rv, "timeout";
            continue;
        }
        list<string> l;
        while (q.size()) {
            push l, q.get().toString();
        }
        push rv, l ? (foldl $1 + "+" + $2, l) : "refused";
    }
    return rv;
}

sub main() {
    Program restricted(PO_NO_CHILD_PO_RESTRICTIONS);
    restricted.setParseOptions(PO_NO_THREAD_CONTROL);
    restricted.parse(Restricted, "restricted");

    Program caller(PO_NO_CHILD_PO_RESTRICTIONS);
    restricted.callFunction("export_to", caller);
    caller.parse(Caller, "caller");
    object worker = caller.callFunction("get_worker");
    foreach string form in (Forms) {
        printf("%s: %s\n", form, run(caller, form, worker).join(" "));
    }
}

main();
