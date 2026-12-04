%modern
# A function of an int, float and bool return type that returns an untyped value that is an immediate of exactly its
# type (qore#5578): AOT code returns it without the return filter (L=ri int, rf float, rb bool); N iterations
int sub f(int a) { return a; }
int sub ret_int(auto v) { return v; }
float sub ret_float(auto v) { return v; }
bool sub ret_bool(auto v) { return v; }
int sub run_ri(int n) {
    list<auto> l = (1, 2);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += ret_int(l[i & 1]);
    }
    return t;
}
int sub run_rf(int n) {
    list<auto> l = (1.5, 2.5);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += ret_float(l[i & 1]) > 2.0 ? 1 : 0;
    }
    return t;
}
int sub run_rb(int n) {
    list<auto> l = (True, False);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += ret_bool(l[i & 1]) ? 1 : 0;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "ri": run_ri(n); break;
    case "rf": run_rf(n); break;
    case "rb": run_rb(n); break;
}
