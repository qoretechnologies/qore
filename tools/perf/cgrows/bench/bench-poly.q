%modern
# polymorphic method calls (#5578 step 5a): L=pc (calls on a typed parameter whose objects cycle through a base class
# and 3 subclasses that override the method), L=pt (calls on an expression receiver alternating between two
# subclasses), L=pr (the same loop over two parameters of the loop's function, whose receivers it holds for the whole
# invocation), L=pm (calls on a typed parameter of a method with more overrides than AOT code calls inline, which the
# runtime dispatches), L=pf (the same with a float method); N iterations
class PBase {
    int next(int v) { return v + 1; }
}
class PA inherits PBase {
    int next(int v) { return v + 2; }
}
class PB inherits PBase {
    int next(int v) { return v + 3; }
}
class PC inherits PBase {
    int next(int v) { return v + 4; }
}
class PM {
    int next(int v) { return v + 1; }
}
class PM1 inherits PM { int next(int v) { return v + 2; } }
class PM2 inherits PM { int next(int v) { return v + 3; } }
class PM3 inherits PM { int next(int v) { return v + 4; } }
class PM4 inherits PM { int next(int v) { return v + 5; } }
class PM5 inherits PM { int next(int v) { return v + 6; } }
class PF {
    float next(float v) { return v * 1.5; }
}
class PF1 inherits PF { float next(float v) { return v * 2.5; } }
class PF2 inherits PF { float next(float v) { return v * 3.5; } }
class PF3 inherits PF { float next(float v) { return v * 4.5; } }
class PF4 inherits PF { float next(float v) { return v * 5.5; } }
class PF5 inherits PF { float next(float v) { return v * 6.5; } }
int sub f(int a) { return a; }
int sub call(PBase o, int v) {
    return o.next(v);
}
int sub run_pc(int n) {
    list<PBase> objs = (new PBase(), new PA(), new PB(), new PC());
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += call(objs[i & 3], i);
    }
    return t;
}
int sub run_pt(int n) {
    PBase a = new PA();
    PBase b = new PC();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (i % 2 ? a : b).next(i);
    }
    return t;
}
int sub loop_pr(PBase a, PBase b, int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (i % 2 ? a : b).next(i);
    }
    return t;
}
int sub run_pr(int n) {
    return loop_pr(new PA(), new PC(), n);
}
int sub call_pm(PM o, int v) {
    return o.next(v);
}
int sub run_pm(int n) {
    list<PM> objs = (new PM1(), new PM2(), new PM3(), new PM4());
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += call_pm(objs[i & 3], i);
    }
    return t;
}
float sub call_pf(PF o, float v) {
    return o.next(v);
}
int sub run_pf(int n) {
    list<PF> objs = (new PF1(), new PF2(), new PF3(), new PF4());
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += call_pf(objs[i & 3], 0.5).toInt();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pc": run_pc(n); break;
    case "pt": run_pt(n); break;
    case "pr": run_pr(n); break;
    case "pm": run_pm(n); break;
    case "pf": run_pf(n); break;
}
