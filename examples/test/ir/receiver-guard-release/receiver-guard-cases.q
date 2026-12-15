%modern
# the cases of receiver-guard-release.qtest: a guard that uses the value of a local, as in exists o && o.m() or
# (o ?? x) && o.m(), before a method call on the local and a later write of the local in the same statement: the
# write destroys the object, as the AST interpreter borrows the guard's operand from the variable, in every execution
# mode and on every tier (qore#8998); see design/temporary-lifetime.md

# Copyright (C) 2026 Qore Technologies, s.r.o.

class E {
    public {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        printf("  dtor %s\n", n);
    }

    string m(auto v) {
        return "m";
    }

    int size() {
        return 1;
    }
}

class Other {
}

string sub mark(string m) {
    printf("  mark %s\n", m);
    return m;
}

string sub raise(string m) {
    throw "X", m;
}

# the value of a call: an untyped local assigned it can hold a reference, and its reads are released at run time
auto sub mk(string n) {
    return new E(n);
}

# exists, with an untyped local assigned the value of a call (the shape of qore#8998), one assigned an object and a
# typed local
sub c_exists(string t) {
    auto o = mk(t);
    bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_exists_new(string t) {
    auto o = new E(t);
    bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_exists_typed(string t) {
    *E o = mk(t);
    bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t);
}

# the truth of the local, !, ||, and the condition of ?:
sub c_truth(string t) {
    auto o = mk(t);
    bool b = o && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_not(string t) {
    auto o = mk(t);
    bool b = !(!o) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_or(string t) {
    auto o = mk(t);
    bool b = (!exists o || o.m(1)) && !(o = NOTHING) && mark(t);
}

sub c_ternary(string t) {
    auto o = mk(t);
    string s = (exists o ? o.m(1) : "") + (o = NOTHING) + mark(t);
}

# comparisons and type tests
sub c_hard_ne(string t) {
    auto o = mk(t);
    bool b = (o !== NOTHING) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_hard_eq(string t) {
    auto o = mk(t);
    bool b = !(o === NOTHING) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_ne(string t) {
    auto o = mk(t);
    bool b = (o != NOTHING) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_instanceof(string t) {
    auto o = mk(t);
    bool b = (o instanceof E) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_not_instanceof(string t) {
    auto o = mk(t);
    bool b = !(o instanceof Other) && o.m(1) && !(o = NOTHING) && mark(t);
}

# ?? and ?*, whose value is the local's: the Phi of the operator forwards the read (the second shape of qore#8998)
sub c_coalesce(string t) {
    auto o = mk(t);
    auto x = 1;
    bool b = (o ?? x) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_coalesce_new(string t) {
    auto o = new E(t);
    auto x = 1;
    bool b = (o ?? x) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_coalesce_typed(string t) {
    *E o = mk(t);
    E x("x" + t);
    bool b = (o ?? x) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_coalesce_constant(string t) {
    auto o = mk(t);
    bool b = (o ?? 1) && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_coalesce_empty(string t) {
    auto o = mk(t);
    auto x = 1;
    bool b = (o ?* x) && o.m(1) && !(o = NOTHING) && mark(t);
}

# a chain of ??: the Phi of the first forwards the read to the Phi of the second
sub c_coalesce_chain(string t) {
    auto o = mk(t);
    auto x;
    auto y = 1;
    bool b = (o ?? x ?? y) && o.m(1) && !(o = NOTHING) && mark(t);
}

# the value of ?? compared and tested
sub c_coalesce_exists(string t) {
    auto o = mk(t);
    auto x = 1;
    bool b = exists (o ?? x) && o.m(1) && !(o = NOTHING) && mark(t);
}

# the value of ?? as the receiver of the call
sub c_coalesce_receiver(string t) {
    *E o = mk(t);
    E x("x" + t);
    string s = (o ?? x).m(1) + (o = NOTHING) + mark(t);
}

# two locals given by ?? and both written: each object is destroyed by its write
sub c_coalesce_two(string t) {
    auto a = mk(t + "a");
    auto c = mk(t + "c");
    bool b = (a ?? c) && a.m(1) && !(a = NOTHING) && !(c = NOTHING) && mark(t);
}

# the receiver used as an argument too (a typed local), and nested guards
sub c_receiver_argument(string t) {
    *E o = mk(t);
    bool b = exists o && o.m(o) && !(o = NOTHING) && mark(t);
}

sub c_nested(string t) {
    auto o = mk(t);
    bool b = exists o && (o instanceof E && (o !== NOTHING ? o.m(1) : "")) && !(o = NOTHING) && mark(t);
}

# an untyped parameter, which can hold a reference: the read is released at run time
sub param_guard(auto o, string t) {
    bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t);
}

sub c_parameter(string t) {
    param_guard(mk(t), t);
}

# in a loop, whose function can be compiled while it runs
sub c_loop(string t) {
    for (int k = 0; k < 3; ++k) {
        auto o = mk(t + k);
        bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t + k);
        auto p = mk(t + "c" + k);
        auto x = 1;
        b = (p ?? x) && p.m(1) && !(p = NOTHING) && mark(t + "c" + k);
    }
}

# in a try block, and an exception after the write
sub c_try(string t) {
    try {
        auto o = mk(t);
        bool b = exists o && o.m(1) && !(o = NOTHING) && mark(t);
    } catch (hash<ExceptionInfo> ex) {
        mark("unexpected " + ex.err);
    }
}

sub c_exception(string t) {
    auto o = mk(t);
    bool b = exists o && o.m(1) && !(o = NOTHING) && raise(t);
}

# the cases whose object lives to the end of the statement in the AST interpreter too
# no write of the local: the local keeps the object
sub n_no_write(string t) {
    auto o = mk(t);
    bool b = exists o && o.m(1) && mark(t);
    mark(t + " end");
}

# a read through a reference, which the AST interpreter keeps to the end of the statement
sub n_reference(string t) {
    auto v = mk(t);
    param_guard(\v, t);
    mark(t + " end");
}

# a temporary as the guard's operand
sub n_temporary(string t) {
    bool b = exists mk(t) && mark(t);
}

# a temporary given by ??: the statement keeps it
sub n_coalesce_temporary(string t) {
    auto o;
    bool b = (o ?? mk(t)) && !(o = NOTHING) && mark(t);
}

# the value of ?? passed to a call, which can keep it
sub n_coalesce_argument(string t) {
    *E o = mk(t);
    E x("x" + t);
    list<auto> l;
    bool b = (push l, (o ?? x)) && !(o = NOTHING) && mark(t);
    mark(t + " end");
}

#! the cases, run in this order in each round
hash<string, code> Cases = {
    "exists": \c_exists(),
    "exists new": \c_exists_new(),
    "exists typed": \c_exists_typed(),
    "truth": \c_truth(),
    "not": \c_not(),
    "or": \c_or(),
    "ternary": \c_ternary(),
    "hard ne": \c_hard_ne(),
    "hard eq": \c_hard_eq(),
    "ne": \c_ne(),
    "instanceof": \c_instanceof(),
    "not instanceof": \c_not_instanceof(),
    "coalesce": \c_coalesce(),
    "coalesce new": \c_coalesce_new(),
    "coalesce typed": \c_coalesce_typed(),
    "coalesce constant": \c_coalesce_constant(),
    "coalesce empty": \c_coalesce_empty(),
    "coalesce chain": \c_coalesce_chain(),
    "coalesce exists": \c_coalesce_exists(),
    "coalesce receiver": \c_coalesce_receiver(),
    "coalesce two": \c_coalesce_two(),
    "receiver argument": \c_receiver_argument(),
    "nested": \c_nested(),
    "parameter": \c_parameter(),
    "loop": \c_loop(),
    "try": \c_try(),
    "exception": \c_exception(),
    "no write": \n_no_write(),
    "reference": \n_reference(),
    "temporary": \n_temporary(),
    "coalesce temporary": \n_coalesce_temporary(),
    "coalesce argument": \n_coalesce_argument(),
};

# each case runs in three rounds through a call reference: with synchronous compilation (QORE_JIT_SYNC_COMPILE),
# the first call of a function through a call reference runs on the IR tier and compiles the function when it returns,
# so with JIT and tiered execution the first round runs the IR interpreter and the others native code; with background
# compilation, the test waits for the compiler after the first round (RECEIVER_GUARD_WAIT_BG)
for (int round = 0; round < 3; ++round) {
    foreach hash<auto> c in (Cases.pairIterator()) {
        printf("%s %d:\n", c.key, round);
        try {
            c.value(sprintf("%s%d", (c.key.split(" ")).join("-"), round));
        } catch (hash<ExceptionInfo> ex) {
            printf("  ! %s %s\n", ex.err, ex.desc);
        }
    }
    if (!round && ENV.RECEIVER_GUARD_WAIT_BG) {
        call_function("dbg_wait_bg_compile_idle");
    }
}
