#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a local read in a branch of ?? or ?: in a loop, which the loop does not write and nothing reads after the loop:
# loop-conditional-reads.qtest runs it in every execution mode, where its output must be that of the AST interpreter;
# the argument is the number of rounds

%modern
%disable-all-warnings

string sub t(auto v) { return exists v ? sprintf("%y ", v) : "- "; }
auto sub idt(auto v) { return v; }

# the guards, right without the repair as well, which keep the forms that it must not change: c_auto, c_float,
# c_no_loop, c_object, c_read_after, c_read_in, c_string and c_typed (whose try block keeps the read from being taken
# over; c_typed_bare is the same target without it); the other functions are the rows, which lost the value

# ?? in a for loop: a plain local, a hash and a list literal, an argument
string sub c_for_local(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { auto a = (o ?? s); r += t(a); } return r; }
string sub c_for_hash(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (o ?? s), "b": i}; r += t(h.a) + t(h.a); } return r; }
string sub c_for_list(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { list<auto> l = ((o ?? s), i); r += t(l[0]); } return r; }
string sub c_for_arg(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { r += t(idt(o ?? s)); } return r; }
string sub c_for_direct(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { r += t(o ?? s); } return r; }
# the kinds of s
string sub c_int(int b) { int s = b; auto o; string r; for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (o ?? s)}; r += t(h.a); } return r; }
string sub c_auto(int b) { auto s = b; auto o; string r; for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (o ?? s)}; r += t(h.a); } return r; }
string sub c_timeout(int b) { timeout s = b; auto o; string r; for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (o ?? s)}; r += t(h.a); } return r; }
string sub c_float(int b) { float s = b * 1.5; auto o; string r; for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (o ?? s)}; r += t(h.a); } return r; }
# while and foreach
string sub c_while(int b) { softint s = b; auto o; string r; int i = 0; while (i++ < 3) { hash<auto> h = {"a": (o ?? s)}; r += t(h.a); } return r; }
string sub c_foreach(int b) { softint s = b; auto o; string r; foreach int i in (xrange(3)) { hash<auto> h = {"a": (o ?? s), "i": i}; r += t(h.a); } return r; }
# nested loops
string sub c_nested(int b) { softint s = b; auto o; string r; for (int i = 0; i < 2; ++i) { for (int j = 0; j < 2; ++j) { auto a = (o ?? s); r += t(a); } } return r; }
# ?: with the read in either branch, and the short form
string sub c_cond_then(int b) { softint s = b; bool c = True; string r; for (int i = 0; i < 3; ++i) { auto a = c ? s : 0; r += t(a); } return r; }
string sub c_cond_else(int b) { softint s = b; bool c = False; string r; for (int i = 0; i < 3; ++i) { auto a = c ? 0 : s; r += t(a); } return r; }
string sub c_cond_short(int b) { softint s = b; int z = 0; string r; for (int i = 0; i < 3; ++i) { auto a = z ?: s; r += t(a); } return r; }
string sub c_cond_arg(int b) { softint s = b; bool c = False; string r; for (int i = 0; i < 3; ++i) { r += t(idt(c ? 0 : s)); } return r; }
# a chain of ??
string sub c_chain(int b) { softint s = b; auto o; auto p; string r; for (int i = 0; i < 3; ++i) { auto a = (o ?? p ?? s); r += t(a); } return r; }
# s read in the loop as well, and after it
string sub c_read_in(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { auto a = (o ?? s); r += t(a) + t(s); } return r; }
string sub c_read_after(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { auto a = (o ?? s); r += t(a); } return r + t(s); }
# a target declared int: no value would raise RUNTIME-TYPE-ERROR
string sub c_typed(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { try { int x = (o ?? s); r += t(x); } catch (hash<ExceptionInfo> ex) { r += ex.err + " "; } } return r; }
# the same without a try block in the function (the caller below catches the exception)
string sub c_typed_bare(int b) { softint s = b; auto o; string r; for (int i = 0; i < 3; ++i) { int x = (o ?? s); r += t(x); } return r; }
# without a loop
string sub c_no_loop(int b) { softint s = b; auto o; string r; { auto a = (o ?? s); r += t(a); } { auto a = (o ?? s); r += t(a); } return r; }

# objects with a destructor: how many are destroyed and when
our list<string> events;
class D { public { int n; } constructor(int n) { self.n = n; } destructor() { events += "d" + n; } }
string sub c_object(int b) {
    events = ();
    {
        D s(b);
        auto o;
        for (int i = 0; i < 3; ++i) {
            auto a = (o ?? s);
            events += "r" + a.n;
        }
        events += "end";
    }
    return events.join(",");
}
string sub c_string(int b) { string s = sprintf("s%d", b); auto o; string r; for (int i = 0; i < 3; ++i) { auto a = (o ?? s); r += t(a); } return r; }

list<string> names = ("c_for_local", "c_for_hash", "c_for_list", "c_for_arg", "c_for_direct", "c_int", "c_auto",
    "c_timeout", "c_float", "c_while", "c_foreach", "c_nested", "c_cond_then", "c_cond_else", "c_cond_short",
    "c_cond_arg", "c_chain", "c_read_in", "c_read_after", "c_typed", "c_typed_bare", "c_no_loop", "c_object",
    "c_string");

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    # ints of more than 48 bits, which are nodes, and a small one
    foreach int b in (9007199254740993, 1766550000000123, 7) {
        foreach string n in (names) {
            string r;
            try {
                r = call_function(n, b);
            } catch (hash<ExceptionInfo> ex) {
                r = ex.err;
            }
            printf("%s %d: %s\n", n, b, r);
        }
    }
}
