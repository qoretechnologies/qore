%modern
# calls whose code the call chooses before its arguments (qore#8409, qore#8419, qore#8536): the call of a method on a
# receiver of an unresolved type with an argument that can have side effects pins the code of a member of the name
# first; L=pu (a method of an untyped receiver, side-effecting argument: pinned, the name is no member), pn (control:
# the same call on a receiver of the class, whose method the parser resolves: not pinned), pc (a member that holds a
# closure, side-effecting argument: the pin finds the member); N iterations
class C {
    public { code<int(int)> cb = int sub (int a) { return a + 2; }; }
    int m(int a) { return a + 1; }
}
# called by the dead statements that the row tool inserts
int sub f(int a) { return a; }
int sub run_pu(int n) {
    int t = 0;
    auto o = new C();
    for (int i = 0; i < n; ++i) {
        t += o.m(f(i));
    }
    return t;
}
int sub run_pn(int n) {
    int t = 0;
    C o();
    for (int i = 0; i < n; ++i) {
        t += o.m(f(i));
    }
    return t;
}
int sub run_pc(int n) {
    int t = 0;
    auto o = new C();
    for (int i = 0; i < n; ++i) {
        t += o.cb(f(i));
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pu": run_pu(n); break;
    case "pn": run_pn(n); break;
    case "pc": run_pc(n); break;
}
