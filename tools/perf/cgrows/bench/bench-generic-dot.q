%modern
# A generic method called with explicit type arguments through a dot-eval site (qore#5578): AOT native code finds the
# explicit type arguments of the slot's expression on every call (L=gd); N iterations
class C {
    T echo<T>(T value) { return value; }
}
int sub f(int a) { return a; }
int sub run_gd(int n) {
    C o();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.echo<int>(i);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "gd": run_gd(n); break;
}
