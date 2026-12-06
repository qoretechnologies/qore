%modern
# typed containers of mortal derived types (#6419): the loop calls a function of a Program created with
# Program::constructor(), whose derived types of its own declarations are mortal: L=ml (a list<Foo> made and released),
# mh (a hash<string, Foo> made and released), il (the control: a list<int>, whose type is immortal), mo (an object
# made and released, whose class type is not a derived type); N iterations
int sub f(int a) { return a + 1; }
const Src = "class Foo { public { int x = 1; } }
Foo sub mkfoo() { return new Foo(); }
int sub ml(Foo f) { list<Foo> l = (f,); return l.size(); }
int sub mh(Foo f) { hash<string, Foo> h = {\"a\": f}; return h.size(); }
int sub il(int i) { list<int> l = (i,); return l.size(); }
int sub mo() { Foo f(); return f.x; }";
Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
p.parse(Src, "bench-mortal");
object foo = p.callFunction("mkfoo");
int sub run_ml(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += p.callFunction("ml", foo);
    }
    return t;
}
int sub run_mh(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += p.callFunction("mh", foo);
    }
    return t;
}
int sub run_il(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += p.callFunction("il", i);
    }
    return t;
}
int sub run_mo(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += p.callFunction("mo");
    }
    return t;
}
int n = ENV.N.toInt();
int rv;
switch (ENV.L) {
    case "ml": rv = run_ml(n); break;
    case "mh": rv = run_mh(n); break;
    case "il": rv = run_il(n); break;
    case "mo": rv = run_mo(n); break;
    default: throw "BAD-LOOP", ENV.L;
}
if (ENV.P) { printf("%s %d\n", ENV.L, rv); }
