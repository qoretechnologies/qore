%modern
# An int pushed to a fresh list<int> local in place (qore#5578): a small native int, a native int wider than 48 bits
# (which a NaN-boxed value holds in a box), and a wide int read from a list element (in the box it is in).
int sub f(int a) { return a + 1; }
int sub run_ip(int n) {
    int t = 0;
    int seed = 7;
    list<int> data = ();
    for (int i = 0; i < n; ++i) {
        seed = (seed * 33 + 17) & 65535;
        push data, seed;
        t += seed;
    }
    return t + data.size();
}
int sub run_iw(int n) {
    int t = 0;
    int seed = 7;
    list<int> data = ();
    for (int i = 0; i < n; ++i) {
        seed = (seed * 33 + 17) & 65535;
        push data, seed | 0x4000000000000;
        t += seed;
    }
    return t + data.size();
}
int sub run_ib(int n) {
    int t = 0;
    list<int> src = (0x4000000000001, 0x4000000000002, 0x4000000000003, 0x4000000000004);
    list<int> data = ();
    for (int i = 0; i < n; ++i) {
        int v = src[i & 3];
        push data, v;
        t += i;
    }
    return t + data.size();
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "ip": run_ip(n); break;
    case "iw": run_iw(n); break;
    case "ib": run_ib(n); break;
}
