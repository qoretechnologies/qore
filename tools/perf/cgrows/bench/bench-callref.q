%modern
# Copyright (C) 2026 Qore Technologies, s.r.o.
# call reference and closure loops (qore#7028): L=fr (function reference), fr0 (function reference without
# arguments), cr (object method reference), sm (static method reference), br (builtin function reference), cf
# (call_function() of a function reference), cfa (call_function_args()), cl (closure), clc (closure with a captured
# local), mpr (map with a function reference); N iterations
class C {
    int m(int a) { return a + 1; }
    static int s(int a) { return a + 1; }
}
int sub f(int a) { return a + 1; }
int sub g() { return 1; }
int sub run_fr(int n) {
    code r = \f();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int sub run_fr0(int n) {
    code r = \g();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r();
    }
    return t;
}
int sub run_cr(int n) {
    C o();
    code r = \o.m();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int sub run_sm(int n) {
    code r = \C::s();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int sub run_br(int n) {
    code r = \abs();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int sub run_cf(int n) {
    code c = \f();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += call_function(c, i);
    }
    return t;
}
int sub run_cfa(int n) {
    code c = \f();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += call_function_args(c, (i,));
    }
    return t;
}
int sub run_cl(int n) {
    code c = int sub (int a) { return a + 1; };
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += c(i);
    }
    return t;
}
int sub run_clc(int n) {
    int k = 1;
    code c = int sub (int a) { return a + k; };
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += c(i);
    }
    return t;
}
int sub run_mpr(int n) {
    code r = \f();
    list<int> l = (1,);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (map r($1), l)[0];
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "fr": run_fr(n); break;
    case "fr0": run_fr0(n); break;
    case "cr": run_cr(n); break;
    case "sm": run_sm(n); break;
    case "br": run_br(n); break;
    case "cf": run_cf(n); break;
    case "cfa": run_cfa(n); break;
    case "cl": run_cl(n); break;
    case "clc": run_clc(n); break;
    case "mpr": run_mpr(n); break;
}
