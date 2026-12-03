%modern
# calls at a pseudo-method call site of objects whose class defines a method of the name (qore#8160): L=om
# (className() of an object local of a class that defines it), L=sm (uniqueHash() of a Socket local holding an object
# of a subclass that defines it); L=dm (an ordinary method of an object in an untyped local, a call by a name that
# is not that of a pseudo-method); L=pm (the same call of objects of 3 classes, a polymorphic site that the site's
# cache holds); L=mm (the same call of objects of 6 classes, a megamorphic site, more than the cache holds); L=gm (a
# call of a name that the class has no method of, which its methodGate() handles); N iterations
class OwnClassName {
    string className() {
        return "own";
    }
}
class Plain {
    int get() {
        return 1;
    }
}
class P0 { int get() { return 0; } }
class P1 { int get() { return 1; } }
class P2 { int get() { return 2; } }
class P3 { int get() { return 3; } }
class P4 { int get() { return 4; } }
class P5 { int get() { return 5; } }
class MethodGateCall {
    auto methodGate(string name, ...) {
        return 1;
    }
}
class SubSocket inherits Socket {
    string uniqueHash() {
        return "sub";
    }
}
int sub f(int a) { return a; }
int sub run_om(int n) {
    object o = new OwnClassName();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.className().size();
    }
    return t;
}
int sub run_sm(int n) {
    Socket s = new SubSocket();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += s.uniqueHash().size();
    }
    return t;
}
int sub run_dm(int n) {
    auto o = new Plain();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.get();
    }
    return t;
}
int sub run_poly(int n, list<auto> objs) {
    int t = 0;
    int c = objs.size();
    for (int i = 0; i < n; ++i) {
        auto o = objs[i % c];
        t += o.get();
    }
    return t;
}
int sub run_gm(int n) {
    auto o = new MethodGateCall();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.get();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "om": printf("%d\n", run_om(n)); break;
    case "sm": printf("%d\n", run_sm(n)); break;
    case "dm": printf("%d\n", run_dm(n)); break;
    case "pm": printf("%d\n", run_poly(n, (new P0(), new P1(), new P2()))); break;
    case "mm": printf("%d\n", run_poly(n, (new P0(), new P1(), new P2(), new P3(), new P4(), new P5()))); break;
    case "gm": printf("%d\n", run_gm(n)); break;
}
