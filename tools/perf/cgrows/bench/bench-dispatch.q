%modern
# method calls that native code dispatches at run time (qore#8060): L=qp (Queue::push() of a builtin class), qs
# (Queue::size()), vm (a method of a class called on an object of a subclass that overrides it, found by name),
# cp (copy() of an object); N iterations
class B {
    int m(int a) { return a + 1; }
}
class D inherits B {
    int m(int a) { return a + 2; }
}
class C {
    public { int a = 1; }
}
int sub f(int a) { return a + 1; }
int sub run_qp(int n) {
    Queue q();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        q.push(i);
        ++t;
    }
    return t;
}
int sub run_qs(int n) {
    Queue q();
    q.push(1);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += q.size();
    }
    return t;
}
int sub run_vm(int n) {
    B o = new D();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.m(i);
    }
    return t;
}
int sub run_cp(int n) {
    C o();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += o.copy().a;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "qp": run_qp(n); break;
    case "qs": run_qs(n); break;
    case "vm": run_vm(n); break;
    case "cp": run_cp(n); break;
}
