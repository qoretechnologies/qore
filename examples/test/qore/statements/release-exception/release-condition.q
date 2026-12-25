#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a compound assignment whose value is a condition and whose operand is a temporary object with a destructor that raises
# an exception (qore#10074); release-condition.qtest runs it in every execution mode, where its output must be that of
# the AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

our string got = "";
our int our_int = 5;

class D {
    destructor() {
        got += "~ ";
        throw "DESTR", "d";
    }
}

# a reference to a member without a value gives the result of the gate, a new object, for each read
class H {
    auto memberGate(string k) {
        return new D();
    }
}

class C {
    public {
        int i = 5;
    }
}

sub out(string s) {
    got += s + " ";
}

D sub mk() {
    return new D();
}

sub if_add_local_call() {
    int x = 5;
    try {
        if ((x += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_untyped_call() {
    auto x = 5;
    try {
        if ((x += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_empty_call() {
    *int x;
    try {
        if ((x += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_add_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_add_global_call() {
    our_int = 5;
    try {
        if ((our_int += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_add_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_add_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_add_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_add_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x += mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_add_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x += r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_local_call() {
    int x = 5;
    try {
        if ((x -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_untyped_call() {
    auto x = 5;
    try {
        if ((x -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_empty_call() {
    *int x;
    try {
        if ((x -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_sub_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_sub_global_call() {
    our_int = 5;
    try {
        if ((our_int -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_sub_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_sub_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_sub_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_sub_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x -= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_sub_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x -= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_local_call() {
    int x = 5;
    try {
        if ((x *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_untyped_call() {
    auto x = 5;
    try {
        if ((x *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_empty_call() {
    *int x;
    try {
        if ((x *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_mul_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_mul_global_call() {
    our_int = 5;
    try {
        if ((our_int *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_mul_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_mul_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_mul_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_mul_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x *= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_mul_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x *= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_local_call() {
    int x = 5;
    try {
        if ((x &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_untyped_call() {
    auto x = 5;
    try {
        if ((x &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_empty_call() {
    *int x;
    try {
        if ((x &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_and_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_and_global_call() {
    our_int = 5;
    try {
        if ((our_int &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_and_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_and_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_and_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_and_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x &= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_and_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x &= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_local_call() {
    int x = 5;
    try {
        if ((x |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_untyped_call() {
    auto x = 5;
    try {
        if ((x |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_empty_call() {
    *int x;
    try {
        if ((x |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_or_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_or_global_call() {
    our_int = 5;
    try {
        if ((our_int |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_or_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_or_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_or_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_or_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x |= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_or_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x |= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_local_call() {
    int x = 5;
    try {
        if ((x ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_untyped_call() {
    auto x = 5;
    try {
        if ((x ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_empty_call() {
    *int x;
    try {
        if ((x ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_xor_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_xor_global_call() {
    our_int = 5;
    try {
        if ((our_int ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_xor_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_xor_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_xor_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_xor_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x ^= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_xor_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x ^= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_local_call() {
    int x = 5;
    try {
        if ((x <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_untyped_call() {
    auto x = 5;
    try {
        if ((x <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_empty_call() {
    *int x;
    try {
        if ((x <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_shl_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_shl_global_call() {
    our_int = 5;
    try {
        if ((our_int <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_shl_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_shl_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_shl_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_shl_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x <<= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shl_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x <<= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_local_call() {
    int x = 5;
    try {
        if ((x >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_local_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        if ((x >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_untyped_call() {
    auto x = 5;
    try {
        if ((x >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_untyped_gate() {
    H h();
    auto r = \h.thr;
    auto x = 5;
    try {
        if ((x >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_empty_call() {
    *int x;
    try {
        if ((x >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_empty_gate() {
    H h();
    auto r = \h.thr;
    *int x;
    try {
        if ((x >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_element_call() {
    hash<auto> x = {"a": 5};
    try {
        if ((x.a >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_shr_element_gate() {
    H h();
    auto r = \h.thr;
    hash<auto> x = {"a": 5};
    try {
        if ((x.a >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x.a));
}

sub if_shr_global_call() {
    our_int = 5;
    try {
        if ((our_int >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_shr_global_gate() {
    H h();
    auto r = \h.thr;
    our_int = 5;
    try {
        if ((our_int >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", our_int));
}

sub if_shr_member_call() {
    C c(); c.i = 5;
    try {
        if ((c.i >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_shr_member_gate() {
    H h();
    auto r = \h.thr;
    C c(); c.i = 5;
    try {
        if ((c.i >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", c.i));
}

sub if_shr_closure_call() {
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x >>= mk()) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub if_shr_closure_gate() {
    H h();
    auto r = \h.thr;
    int x = 5; code f = int sub () { return x; };
    try {
        if ((x >>= r) || True) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub while_add_call() {
    int x = 5;
    try {
        while (x += mk()) {
            out("in");
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub while_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        while (x += r) {
            out("in");
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub while_mul_call() {
    int x = 5;
    try {
        while (x *= mk()) {
            out("in");
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub while_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        while (x *= r) {
            out("in");
            break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub for_add_call() {
    int x = 5;
    try {
        for (int i = 0; i < 1 && ((x += mk()) || True); ++i) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub for_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        for (int i = 0; i < 1 && ((x += r) || True); ++i) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub for_mul_call() {
    int x = 5;
    try {
        for (int i = 0; i < 1 && ((x *= mk()) || True); ++i) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub for_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        for (int i = 0; i < 1 && ((x *= r) || True); ++i) {
            out("in");
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub ternary_add_call() {
    int x = 5;
    try {
        string s = (x += mk()) ? "yes" : "no";
        out(s);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub ternary_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        string s = (x += r) ? "yes" : "no";
        out(s);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub ternary_mul_call() {
    int x = 5;
    try {
        string s = (x *= mk()) ? "yes" : "no";
        out(s);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub ternary_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        string s = (x *= r) ? "yes" : "no";
        out(s);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub not_add_call() {
    int x = 5;
    try {
        bool b = !(x += mk());
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub not_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        bool b = !(x += r);
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub not_mul_call() {
    int x = 5;
    try {
        bool b = !(x *= mk());
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub not_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        bool b = !(x *= r);
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub and_add_call() {
    int x = 5;
    try {
        bool b = (x += mk()) && True;
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub and_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        bool b = (x += r) && True;
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub and_mul_call() {
    int x = 5;
    try {
        bool b = (x *= mk()) && True;
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub and_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        bool b = (x *= r) && True;
        out(b ? "yes" : "no");
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub switch_add_call() {
    int x = 5;
    try {
        switch (x += mk()) {
            default: out("in"); break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub switch_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        switch (x += r) {
            default: out("in"); break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub switch_mul_call() {
    int x = 5;
    try {
        switch (x *= mk()) {
            default: out("in"); break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub switch_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        switch (x *= r) {
            default: out("in"); break;
        }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub do_add_call() {
    int x = 5;
    try {
        do {
            out("in");
        } while ((x += mk()) && False);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub do_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        do {
            out("in");
        } while ((x += r) && False);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub do_mul_call() {
    int x = 5;
    try {
        do {
            out("in");
        } while ((x *= mk()) && False);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub do_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    try {
        do {
            out("in");
        } while ((x *= r) && False);
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("caught " + ex.err);
    }
    out(sprintf("%y", x));
}

sub exit_add_call() {
    int x = 5;
    on_exit out("exit");
    on_error out("error");
    if ((x += mk()) || True) {
        out("in");
    }
    out("after");
}

sub loop_add_call() {
    int x = 5;
    for (int i = 0; i < 3; ++i) {
        try {
            if ((x += mk()) || True) {
                out("in");
            }
        } catch (hash<ExceptionInfo> ex) {
            out("caught " + ex.err);
            continue;
        }
        out("after");
    }
    out(sprintf("%y", x));
}

sub exit_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    on_exit out("exit");
    on_error out("error");
    if ((x += r) || True) {
        out("in");
    }
    out("after");
}

sub loop_add_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    for (int i = 0; i < 3; ++i) {
        try {
            if ((x += r) || True) {
                out("in");
            }
        } catch (hash<ExceptionInfo> ex) {
            out("caught " + ex.err);
            continue;
        }
        out("after");
    }
    out(sprintf("%y", x));
}

sub exit_mul_call() {
    int x = 5;
    on_exit out("exit");
    on_error out("error");
    if ((x *= mk()) || True) {
        out("in");
    }
    out("after");
}

sub loop_mul_call() {
    int x = 5;
    for (int i = 0; i < 3; ++i) {
        try {
            if ((x *= mk()) || True) {
                out("in");
            }
        } catch (hash<ExceptionInfo> ex) {
            out("caught " + ex.err);
            continue;
        }
        out("after");
    }
    out(sprintf("%y", x));
}

sub exit_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    on_exit out("exit");
    on_error out("error");
    if ((x *= r) || True) {
        out("in");
    }
    out("after");
}

sub loop_mul_gate() {
    H h();
    auto r = \h.thr;
    int x = 5;
    for (int i = 0; i < 3; ++i) {
        try {
            if ((x *= r) || True) {
                out("in");
            }
        } catch (hash<ExceptionInfo> ex) {
            out("caught " + ex.err);
            continue;
        }
        out("after");
    }
    out(sprintf("%y", x));
}

const forms = {
    "if_add_local_call": \if_add_local_call(),
    "if_add_local_gate": \if_add_local_gate(),
    "if_add_untyped_call": \if_add_untyped_call(),
    "if_add_untyped_gate": \if_add_untyped_gate(),
    "if_add_empty_call": \if_add_empty_call(),
    "if_add_empty_gate": \if_add_empty_gate(),
    "if_add_element_call": \if_add_element_call(),
    "if_add_element_gate": \if_add_element_gate(),
    "if_add_global_call": \if_add_global_call(),
    "if_add_global_gate": \if_add_global_gate(),
    "if_add_member_call": \if_add_member_call(),
    "if_add_member_gate": \if_add_member_gate(),
    "if_add_closure_call": \if_add_closure_call(),
    "if_add_closure_gate": \if_add_closure_gate(),
    "if_sub_local_call": \if_sub_local_call(),
    "if_sub_local_gate": \if_sub_local_gate(),
    "if_sub_untyped_call": \if_sub_untyped_call(),
    "if_sub_untyped_gate": \if_sub_untyped_gate(),
    "if_sub_empty_call": \if_sub_empty_call(),
    "if_sub_empty_gate": \if_sub_empty_gate(),
    "if_sub_element_call": \if_sub_element_call(),
    "if_sub_element_gate": \if_sub_element_gate(),
    "if_sub_global_call": \if_sub_global_call(),
    "if_sub_global_gate": \if_sub_global_gate(),
    "if_sub_member_call": \if_sub_member_call(),
    "if_sub_member_gate": \if_sub_member_gate(),
    "if_sub_closure_call": \if_sub_closure_call(),
    "if_sub_closure_gate": \if_sub_closure_gate(),
    "if_mul_local_call": \if_mul_local_call(),
    "if_mul_local_gate": \if_mul_local_gate(),
    "if_mul_untyped_call": \if_mul_untyped_call(),
    "if_mul_untyped_gate": \if_mul_untyped_gate(),
    "if_mul_empty_call": \if_mul_empty_call(),
    "if_mul_empty_gate": \if_mul_empty_gate(),
    "if_mul_element_call": \if_mul_element_call(),
    "if_mul_element_gate": \if_mul_element_gate(),
    "if_mul_global_call": \if_mul_global_call(),
    "if_mul_global_gate": \if_mul_global_gate(),
    "if_mul_member_call": \if_mul_member_call(),
    "if_mul_member_gate": \if_mul_member_gate(),
    "if_mul_closure_call": \if_mul_closure_call(),
    "if_mul_closure_gate": \if_mul_closure_gate(),
    "if_and_local_call": \if_and_local_call(),
    "if_and_local_gate": \if_and_local_gate(),
    "if_and_untyped_call": \if_and_untyped_call(),
    "if_and_untyped_gate": \if_and_untyped_gate(),
    "if_and_empty_call": \if_and_empty_call(),
    "if_and_empty_gate": \if_and_empty_gate(),
    "if_and_element_call": \if_and_element_call(),
    "if_and_element_gate": \if_and_element_gate(),
    "if_and_global_call": \if_and_global_call(),
    "if_and_global_gate": \if_and_global_gate(),
    "if_and_member_call": \if_and_member_call(),
    "if_and_member_gate": \if_and_member_gate(),
    "if_and_closure_call": \if_and_closure_call(),
    "if_and_closure_gate": \if_and_closure_gate(),
    "if_or_local_call": \if_or_local_call(),
    "if_or_local_gate": \if_or_local_gate(),
    "if_or_untyped_call": \if_or_untyped_call(),
    "if_or_untyped_gate": \if_or_untyped_gate(),
    "if_or_empty_call": \if_or_empty_call(),
    "if_or_empty_gate": \if_or_empty_gate(),
    "if_or_element_call": \if_or_element_call(),
    "if_or_element_gate": \if_or_element_gate(),
    "if_or_global_call": \if_or_global_call(),
    "if_or_global_gate": \if_or_global_gate(),
    "if_or_member_call": \if_or_member_call(),
    "if_or_member_gate": \if_or_member_gate(),
    "if_or_closure_call": \if_or_closure_call(),
    "if_or_closure_gate": \if_or_closure_gate(),
    "if_xor_local_call": \if_xor_local_call(),
    "if_xor_local_gate": \if_xor_local_gate(),
    "if_xor_untyped_call": \if_xor_untyped_call(),
    "if_xor_untyped_gate": \if_xor_untyped_gate(),
    "if_xor_empty_call": \if_xor_empty_call(),
    "if_xor_empty_gate": \if_xor_empty_gate(),
    "if_xor_element_call": \if_xor_element_call(),
    "if_xor_element_gate": \if_xor_element_gate(),
    "if_xor_global_call": \if_xor_global_call(),
    "if_xor_global_gate": \if_xor_global_gate(),
    "if_xor_member_call": \if_xor_member_call(),
    "if_xor_member_gate": \if_xor_member_gate(),
    "if_xor_closure_call": \if_xor_closure_call(),
    "if_xor_closure_gate": \if_xor_closure_gate(),
    "if_shl_local_call": \if_shl_local_call(),
    "if_shl_local_gate": \if_shl_local_gate(),
    "if_shl_untyped_call": \if_shl_untyped_call(),
    "if_shl_untyped_gate": \if_shl_untyped_gate(),
    "if_shl_empty_call": \if_shl_empty_call(),
    "if_shl_empty_gate": \if_shl_empty_gate(),
    "if_shl_element_call": \if_shl_element_call(),
    "if_shl_element_gate": \if_shl_element_gate(),
    "if_shl_global_call": \if_shl_global_call(),
    "if_shl_global_gate": \if_shl_global_gate(),
    "if_shl_member_call": \if_shl_member_call(),
    "if_shl_member_gate": \if_shl_member_gate(),
    "if_shl_closure_call": \if_shl_closure_call(),
    "if_shl_closure_gate": \if_shl_closure_gate(),
    "if_shr_local_call": \if_shr_local_call(),
    "if_shr_local_gate": \if_shr_local_gate(),
    "if_shr_untyped_call": \if_shr_untyped_call(),
    "if_shr_untyped_gate": \if_shr_untyped_gate(),
    "if_shr_empty_call": \if_shr_empty_call(),
    "if_shr_empty_gate": \if_shr_empty_gate(),
    "if_shr_element_call": \if_shr_element_call(),
    "if_shr_element_gate": \if_shr_element_gate(),
    "if_shr_global_call": \if_shr_global_call(),
    "if_shr_global_gate": \if_shr_global_gate(),
    "if_shr_member_call": \if_shr_member_call(),
    "if_shr_member_gate": \if_shr_member_gate(),
    "if_shr_closure_call": \if_shr_closure_call(),
    "if_shr_closure_gate": \if_shr_closure_gate(),
    "while_add_call": \while_add_call(),
    "while_add_gate": \while_add_gate(),
    "while_mul_call": \while_mul_call(),
    "while_mul_gate": \while_mul_gate(),
    "for_add_call": \for_add_call(),
    "for_add_gate": \for_add_gate(),
    "for_mul_call": \for_mul_call(),
    "for_mul_gate": \for_mul_gate(),
    "ternary_add_call": \ternary_add_call(),
    "ternary_add_gate": \ternary_add_gate(),
    "ternary_mul_call": \ternary_mul_call(),
    "ternary_mul_gate": \ternary_mul_gate(),
    "not_add_call": \not_add_call(),
    "not_add_gate": \not_add_gate(),
    "not_mul_call": \not_mul_call(),
    "not_mul_gate": \not_mul_gate(),
    "and_add_call": \and_add_call(),
    "and_add_gate": \and_add_gate(),
    "and_mul_call": \and_mul_call(),
    "and_mul_gate": \and_mul_gate(),
    "switch_add_call": \switch_add_call(),
    "switch_add_gate": \switch_add_gate(),
    "switch_mul_call": \switch_mul_call(),
    "switch_mul_gate": \switch_mul_gate(),
    "do_add_call": \do_add_call(),
    "do_add_gate": \do_add_gate(),
    "do_mul_call": \do_mul_call(),
    "do_mul_gate": \do_mul_gate(),
    "exit_add_call": \exit_add_call(),
    "loop_add_call": \loop_add_call(),
    "exit_add_gate": \exit_add_gate(),
    "loop_add_gate": \loop_add_gate(),
    "exit_mul_call": \exit_mul_call(),
    "loop_mul_call": \loop_mul_call(),
    "exit_mul_gate": \exit_mul_gate(),
    "loop_mul_gate": \loop_mul_gate(),
};

int rounds = (ARGV[0] ?? "1").toInt();
for (int r = 0; r < rounds; ++r) {
    foreach hash<auto> i in (forms.pairIterator()) {
        got = "";
        code c = i.value;
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            got += "!" + ex.err + (ex.next ? " and another" : "");
        }
        printf("%s: %s\n", i.key, got);
    }
}
