%modern
# pseudo-method calls on objects whose class does not define a method of the name (qore#8144): L=ou (uniqueHash() of
# a Socket local), L=oc (className() of an object of a user class), L=ot (typeCode() of an object in an untyped
# local); N iterations
class C {
}
int sub f(int a) { return a; }
int sub run_ou(int n) {
    Socket s();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += s.uniqueHash().size();
    }
    return t;
}
int sub run_oc(int n) {
    C c();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += c.className().size();
    }
    return t;
}
int sub run_ot(int n) {
    auto c = new C();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += c.typeCode();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "ou": printf("%d\n", run_ou(n)); break;
    case "oc": printf("%d\n", run_oc(n)); break;
    case "ot": printf("%d\n", run_ot(n)); break;
}
