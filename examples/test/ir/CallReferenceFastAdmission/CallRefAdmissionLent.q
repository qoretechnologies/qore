#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls through references bound to an object and its method that the code of a class made (qore#5725, qore#8007): in
# a Program without restrictions, and in one restricted from a domain that no host grant lends (process control), they
# take the fast path in the compiled execution modes; in a Program restricted from a domain that a host grant lends
# (here the file system), whose classes have a lent-domain gate that is set, the generic call path makes them as the
# creator's calls (in the class context of the code that made the reference when the calling code has another one),
# and so they take the generic call path.
#
# Prints the result of each case.  With the argument "report" (debug builds), it prints instead whether the calls
# through the reference took the fast path (dbg_method_reference_fast_calls()).

%modern
%no-child-restrictions

const N = 200;

bool report = ARGV[0] == "report";

#! the code of each Program: a reference made by the code of class C, called by code without a class context, by C's
#! own code, and by the code of another class; in the lent-gated Program, the call by C's own code (run_self) takes the
#! generic call path although the generic call path makes no substitution there (the calling code's class is the
#! creator's): the fast call declines every reference whose creator's gate is set (the condition for entering
#! evalFlagged()), which is conservative
const Source = "%modern

# the object of the reference that C::make() makes: a reference holds its object weakly
our *C kept;

class C {
    int m(int x) {
        return x + 1;
    }

    static code make() {
        kept = new C();
        return \\kept.m();
    }

    code makeSelf() {
        return \\self.m();
    }

    int runSelf(int n) {
        code r = \\self.m();
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += r(i);
        }
        return t;
    }
}

class D {
    static int run(code r, int n) {
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += r(i);
        }
        return t;
    }
}

int sub run_static_made(int n) {
    code r = C::make();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}

int sub run_self(int n) {
    C c();
    return c.runSelf(n);
}

int sub run_other_class(int n) {
    C c();
    return D::run(c.makeSelf(), n);
}
";

int sub counter() {
    if (!report || !Option::HAVE_LIBRARY_DEBUGGING || !exists_function("dbg_method_reference_fast_calls")) {
        return 0;
    }
    return call_function("dbg_method_reference_fast_calls");
}

sub run_program(string label, int po) {
    Program p(PO_NEW_STYLE | po);
    p.parse(Source, label);
    foreach string func in (("run_static_made", "run_self", "run_other_class")) {
        int before = counter();
        auto r = p.callFunction(func, N);
        int calls = counter() - before;
        if (report) {
            printf("%s, %s: %s\n", label, func, calls ? "fast" : "generic");
        } else {
            printf("%s, %s: %y\n", label, func, r);
        }
    }
}

run_program("unrestricted", 0);
run_program("lent-gated", PO_NO_FILESYSTEM);
# after the lent-gated Program, so that the process-wide gate of the owner rules is open
run_program("restricted, not lent-gated", PO_NO_PROCESS_CONTROL);
