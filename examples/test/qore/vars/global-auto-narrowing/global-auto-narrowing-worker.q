#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

%modern

# 1. Issue #10450 Example 1: our hash<auto> (forward & reversed method order)
our hash<auto> ex1_opts;
class Ex1Forward {
    string run() { return one(); }
    string one() {
        foreach auto value in ((False, "true")) { ex1_opts = exists value ? {"k": value} : {}; }
        return "ok";
    }
    other() { ex1_opts = {}; ex1_opts = {"k": True}; }
}

our hash<auto> ex1_opts_rev;
class Ex1Reversed {
    other() { ex1_opts_rev = {}; ex1_opts_rev = {"k": True}; }
    string one() {
        foreach auto value in ((False, "true")) { ex1_opts_rev = exists value ? {"k": value} : {}; }
        return "ok";
    }
    string run() { return one(); }
}

# 2. Issue #10450 Example 2: our auto (forward & reversed method order)
our auto ex2_x;
class Ex2Forward {
    auto run() { setS(); return add(); }
    setS() { ex2_x = "a"; }
    auto add() { return ex2_x + 1; }
    never() { ex2_x = 1; }
}

our auto ex2_x_rev;
class Ex2Reversed {
    never() { ex2_x_rev = 1; }
    auto add() { return ex2_x_rev + 1; }
    setS() { ex2_x_rev = "a"; }
    auto run() { setS(); return add(); }
}

# 3. Issue #10450 Example 3: our hash<auto> (forward & reversed method order)
our hash<auto> ex3_h;
class Ex3Forward {
    hash<auto> f1_int() { auto v = 1; ex3_h = {"k": v}; ex3_h.k = 5; return ex3_h; }
    string f1_str_err() {
        auto v = "true";
        ex3_h = {"k": v};
        try {
            ex3_h.k = 5;
            return "unexpected-ok";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
    f2() { ex3_h = {"k": True}; }
}

our hash<auto> ex3_h_rev;
class Ex3Reversed {
    f2() { ex3_h_rev = {"k": True}; }
    hash<auto> f1_int() { auto v = 1; ex3_h_rev = {"k": v}; ex3_h_rev.k = 5; return ex3_h_rev; }
    string f1_str_err() {
        auto v = "true";
        ex3_h_rev = {"k": v};
        try {
            ex3_h_rev.k = 5;
            return "unexpected-ok";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
}

# 4. thread_local auto, hash<auto>, list<auto>
thread_local auto tl_x;
thread_local hash<auto> tl_h;
thread_local list<auto> tl_l;
class ThreadLocalCases {
    never() { tl_x = 1; tl_h = {"k": True}; tl_l = (True,); }
    auto runAuto() { tl_x = "a"; return tl_x + 1; }
    hash<auto> runHash() { tl_h = {"k": 1}; tl_h.k = 5; return tl_h; }
    list<auto> runList() { tl_l = (1,); tl_l += 5; return tl_l; }
}

# 5. our list<auto>
our list<auto> g_list;
class GlobalListCases {
    never() { g_list = (True,); }
    list<auto> run() { g_list = (1,); g_list += 5; return g_list; }
}

# 6. Top-level locals (auto, hash<auto>, list<auto>) across methods & calls
auto top_x;
hash<auto> top_h = {"k": True};
list<auto> top_l;
class TopLevelLocalCases {
    never() { top_x = 1; top_h = {"k": True}; top_l = (True,); }
    auto runAuto() { top_x = "a"; return top_x + 1; }
    hash<auto> runHash() { top_h = {"k": 1}; top_h.k = 5; return top_h; }
    list<auto> runList() { top_l = (1,); top_l += 5; return top_l; }
}
sub set_top_h_int() { top_h = {"k": 1}; }

# 7. Closure-bound and background-mutated locals
hash<auto> sub closure_mutates_between_stmts() {
    hash<auto> h = {"k": True};
    code c = sub () { h = {"k": 1}; };
    h = {"k": True};
    c();
    h.k = 5;
    return h;
}

hash<auto> sub uncalled_closure_no_leak() {
    hash<auto> h = {"k": 1};
    code c = sub () { h = {"k": True}; };
    h.k = 5;
    return h;
}

hash<auto> sub closure_after_outer_reassign() {
    hash<auto> h = {"k": True};
    code c = sub () { h.k = 5; };
    h = {"k": 1};
    c();
    return h;
}

auto sub closure_auto_mutates() {
    auto x = 1;
    code c = sub () { x = "a"; };
    x = 1;
    c();
    return x + 1;
}

hash<auto> sub background_mutates_local() {
    hash<auto> h = {"k": True};
    Queue q1();
    Queue q2();
    background sub () {
        q1.get();
        h = {"k": 1};
        q2.push(1);
    }();
    h = {"k": True};
    q1.push(1);
    q2.get();
    h.k = 5;
    return h;
}

# 8. Reference-bound local mutated through reference
sub mutate_hash_ref(reference<hash<auto>> r) { r = {"k": 1}; }
sub mutate_auto_ref(reference<auto> r) { r = "a"; }
hash<auto> sub ref_mutates_hash_local() {
    hash<auto> h = {"k": True};
    mutate_hash_ref(\h);
    h.k = 5;
    return h;
}
auto sub ref_mutates_auto_local() {
    auto x = 1;
    mutate_auto_ref(\x);
    return x + 1;
}

# 9. foreach over a global auto variable
our auto g_foreach;
sub foreach_over_global() {
    foreach g_foreach in ((1, 2, 3)) {}
}
auto sub use_foreach_global() {
    g_foreach = "a";
    return g_foreach + 1;
}

# 10. Global auto! runtime stripping preserved
our auto! g_auto_nn;
our hash<auto!> g_hash_nn;
our list<auto!> g_list_nn;
string sub check_global_auto_no_narrow() {
    g_auto_nn = {"a": 1};
    g_auto_nn.b = "x";
    g_hash_nn = {"a": 1};
    g_hash_nn.b = "x";
    g_list_nn = (1, 2);
    g_list_nn += "x";
    return sprintf("%s|%s|%s", g_auto_nn.fullType(), g_hash_nn.fullType(), g_list_nn.fullType());
}

# 11. Child Program parsing later & same Program with PO_ALLOW_REPARSE
our auto g_child_x;
our hash<auto> g_child_h;
sub child_never() { g_child_x = 1; g_child_h = {"k": True}; }

string sub check_child_and_reparse() {
    # Child Program importing globals from parent
    Program child(PO_NEW_STYLE);
    child.importGlobalVariable("g_child_x");
    child.importGlobalVariable("g_child_h");
    child.parse("%modern
auto sub add_x() { return g_child_x + 1; }
hash<auto> sub upd_h() { g_child_h.k = 5; return g_child_h; }
", "child-late-parse");
    g_child_x = "a";
    g_child_h = {"k": 1};
    auto r1 = child.callFunction("add_x");
    hash<auto> r2 = child.callFunction("upd_h");

    # Same Program with PO_ALLOW_REPARSE parsing a second unit later
    Program rp(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    rp.parse("%modern
our auto rx;
our hash<auto> rh;
hash<auto> rtop;
sub never() { rx = 1; rh = {\"k\": True}; rtop = {\"k\": True}; }
sub setup() { rx = \"a\"; rh = {\"k\": 1}; rtop = {\"k\": 1}; }
", "reparse-1");
    rp.parse("%modern
auto sub add_rx() { return rx + 1; }
hash<auto> sub upd_rh() { rh.k = 5; return rh; }
hash<auto> sub upd_rtop() { rtop.k = 5; return rtop; }
", "reparse-2");
    rp.callFunction("setup");
    auto r3 = rp.callFunction("add_rx");
    hash<auto> r4 = rp.callFunction("upd_rh");
    hash<auto> r5 = rp.callFunction("upd_rtop");
    return sprintf("%y|%y|%y|%y|%y", r1, r2.k, r3, r4.k, r5.k);
}


# Global list<auto> element equality: AST must not specialize == to integer comparison from earlier int list
our list<auto> g_eq_list = (3, 4);
bool sub eq_global_list_elem() { return g_eq_list[0] == 3; }
sub set_global_list_float() { g_eq_list = (3.5, 4.5); }

# Execute all checks
Ex1Forward e1f();
Ex1Reversed e1r();
printf("ex1-fwd: %s\n", e1f.run());
printf("ex1-rev: %s\n", e1r.run());

Ex2Forward e2f();
Ex2Reversed e2r();
printf("ex2-fwd: %y\n", e2f.run());
printf("ex2-rev: %y\n", e2r.run());

Ex3Forward e3f();
Ex3Reversed e3r();
printf("ex3-fwd: %y %s\n", e3f.f1_int().k, e3f.f1_str_err());
printf("ex3-rev: %y %s\n", e3r.f1_int().k, e3r.f1_str_err());

ThreadLocalCases tl();
printf("tl: %y %y %y\n", tl.runAuto(), tl.runHash().k, tl.runList());

GlobalListCases gl();
printf("glist: %y\n", gl.run());
bool eq_before = eq_global_list_elem();
set_global_list_float();
printf("glist-eq: %y %y\n", eq_before, eq_global_list_elem());

TopLevelLocalCases tll();
printf("toplocal-methods: %y %y %y\n", tll.runAuto(), tll.runHash().k, tll.runList());
top_h = {"k": True};
set_top_h_int();
top_h.k = 5;
printf("toplocal-call: %y\n", top_h.k);

printf("closure-mut: %y\n", closure_mutates_between_stmts().k);
printf("closure-uncalled: %y\n", uncalled_closure_no_leak().k);
printf("closure-after-reassign: %y\n", closure_after_outer_reassign().k);
printf("closure-auto: %y\n", closure_auto_mutates());
printf("bg-mut: %y\n", background_mutates_local().k);
printf("ref-hash: %y\n", ref_mutates_hash_local().k);
printf("ref-auto: %y\n", ref_mutates_auto_local());

foreach_over_global();
printf("foreach-global: %y\n", use_foreach_global());
printf("auto-no-narrow: %s\n", check_global_auto_no_narrow());
printf("child-reparse: %s\n", check_child_and_reparse());
