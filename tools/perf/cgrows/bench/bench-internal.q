%modern
# objects with private:internal members (qore#6929): L=pi1 (an object with a private:internal member in one class,
# created and destroyed), pi2 (in two classes of its hierarchy), po (an object without private:internal members, the
# control), pr (a read of a private:internal member in a method); N iterations
class I1 {
    private:internal { int a = 1; }
    int get() { return a; }
}
class I2 inherits I1 {
    private:internal { int b = 2; }
    int get2() { return b; }
}
class P0 {
    public { int a = 1; }
}
int sub f(int a) { return a + 1; }
int sub run_pi1(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        I1 o();
        t += o.get();
    }
    return t;
}
int sub run_pi2(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        I2 o();
        t += o.get2();
    }
    return t;
}
int sub run_po(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        P0 o();
        t += o.a;
    }
    return t;
}
int sub run_pr(int n) {
    I1 o();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.get();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pi1": run_pi1(n); break;
    case "pi2": run_pi2(n); break;
    case "po": run_po(n); break;
    case "pr": run_pr(n); break;
}
