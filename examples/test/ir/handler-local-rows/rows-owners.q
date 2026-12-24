#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a member of a local that a handler assigns, by what else uses the local: the function, a closure, only the handler;
# and members of objects
# (qore#9848, qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the
# AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

our hash<auto> seen;
class Hold { public { *int at; string state = "armed"; bool done = False; } }
our hash<string, Hold> holds;
sub thr(int x) { if (x) { throw "E", "x"; } }
hash<auto> sub save() { return {"ctx": {"simulated": True, "data": {"a": 1}}, "k": 2}; }
# only the handler assigns, a nested key
sub nested_key(int x) { bool had = x > -1; *hash<auto> old; if (had) { old = save(); } on_exit { if (had) { if (old.ctx.simulated) { old.ctx.data = {"a": x}; } seen = old; } } thr(1); }
# the handler's own local, filled by map; the function's local is read
sub own_local(int x) { hash<auto> rv = {}; rv.val = {"p": x, "q": NOTHING}; on_exit { hash<auto> bv; map bv{$1.key} = $1.value, rv.val.pairIterator(), exists $1.value; seen = {"ctx": {"data": {"a": bv.p}}}; } thr(1); }
# the function assigns a member after the handler's block
sub own_store_after(int x) { hash<auto> rv = {}; try { { on_exit if (x > -1) { rv.d = {"a": x}; } thr(1); } rv.output = 1; } catch () { } seen = {"ctx": {"data": rv.d}}; throw "E", "x"; }
# a closure captures the local
sub captured(int x) { hash<auto!> i = {}; i += {"status": "error"}; on_exit { i.a = x; seen = {"ctx": {"data": {"a": i.a}}}; } on_error if (x > -1) { i.status = "c"; } code c = sub (int n) { i.calls = n; }; c(1); thr(1); }
# an object, whose member the function assigns too
sub object_own(int x) { *Hold h = holds.a; h.state = "reached"; on_exit { h.at = x; seen = {"ctx": {"data": {"a": holds.a.at}}}; } thr(1); }
# the same, where only the handler assigns the member of the object
sub object_handler_only(int x) { *Hold h = holds.a; on_exit { h.at = x; seen = {"ctx": {"data": {"a": holds.a.at}}}; } thr(1); }
sub object_declared(int x) { Hold h = holds.a; on_exit { h.at = x; h.done = True; seen = {"ctx": {"data": {"a": holds.a.at}}}; } thr(1); }
sub object_auto(int x) { auto h = holds.a; on_error { h.at = x; seen = {"ctx": {"data": {"a": holds.a.at}}}; } thr(1); }
# a compound assignment only in the handler
sub compound(int x) { hash<auto> rv = {"s": "a"}; on_exit { rv.s += "b"; seen = {"ctx": {"data": {"a": rv.s == "ab" ? x : -1}}}; } thr(1); }
sub member(int x) { hash<auto> rv = {"s": 1}; on_exit { rv.a = x; seen = {"ctx": {"data": {"a": rv.a}}}; } on_error { } thr(1); }
hash<string, code> f = {"nested_key": \nested_key(), "own_local": \own_local(), "own_store_after": \own_store_after(), "captured": \captured(), "object_own": \object_own(), "object_handler_only": \object_handler_only(), "object_declared": \object_declared(), "object_auto": \object_auto(), "compound": \compound(), "member": \member()};
holds.a = new Hold();
int rounds = (ARGV[0] ?? "1").toInt();
foreach hash<auto> form in (f.pairIterator()) {
    code c = form.value;
    int bad = 0;
    for (int i = 0; i < rounds; ++i) {
        seen = {};
        string e = "";
        try { c(i); } catch (hash<ExceptionInfo> ex) { e = ex.next ? ex.next.err : ""; }
        if (e || seen.ctx.data.a !== i) { ++bad; }
    }
    printf("%s: %d of %d rounds wrong\n", form.key, bad, rounds);
}
