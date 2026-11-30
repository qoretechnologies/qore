%modern
# calls at a pseudo-method call site of objects whose class defines a method of the name (qore#8160): L=om
# (className() of an object local of a class that defines it), L=sm (uniqueHash() of a Socket local holding an object
# of a subclass that defines it); N iterations
class OwnClassName {
    string className() {
        return "own";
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
int n = ENV.N.toInt();
switch (ENV.L) {
    case "om": printf("%d\n", run_om(n)); break;
    case "sm": printf("%d\n", run_sm(n)); break;
}
