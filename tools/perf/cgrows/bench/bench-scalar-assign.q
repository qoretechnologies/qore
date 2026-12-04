%modern
# A float and a bool local assigned the untyped result of a call, which is an immediate of exactly the local's type
# (qore#5578): native code stores it without the assignment's check (L=af float, ab bool); and the checked int() of
# an untyped parameter that is a float, which native code converts inline (L=ti); N iterations
int sub f(int a) { return a; }
auto sub pick(list<auto> l, int i) { return l[i]; }
int sub to_int(auto v) { return int(v); }
int sub run_af(int n) {
    list<auto> l = (1.5, 2.5);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        float x = pick(l, i & 1);
        t += x > 2.0 ? 1 : 0;
    }
    return t;
}
int sub run_ab(int n) {
    list<auto> l = (True, False);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        bool b = pick(l, i & 1);
        t += b ? 1 : 0;
    }
    return t;
}
int sub run_ti(int n) {
    list<auto> l = (1.5, 2.5);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += to_int(l[i & 1]);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "af": run_af(n); break;
    case "ab": run_ab(n); break;
    case "ti": run_ti(n); break;
}
