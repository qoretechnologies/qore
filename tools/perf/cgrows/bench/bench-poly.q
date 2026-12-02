%modern
# polymorphic method calls (#5578 step 5a): L=pc (calls on a typed parameter whose objects cycle through a base class
# and 3 subclasses that override the method), L=pt (calls on an expression receiver alternating between two
# subclasses); N iterations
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
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pc": run_pc(n); break;
    case "pt": run_pt(n); break;
}
