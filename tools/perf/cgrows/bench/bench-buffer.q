%modern
# A plain buffer<int64> (no module holds it): an element written in place (bw), a view made and released (bv), and a
# view made, written through and released (bvw), the operations whose cost a record of the sharing of the buffer's
# storage must not raise (qore#9576).
int sub f(int a) { return a + 1; }
int sub run_bw(int n) {
    int t = 0;
    buffer<int64> b = new buffer<int64>((1, 2, 3, 4, 5, 6, 7, 8));
    for (int i = 0; i < n; ++i) {
        b[i & 7] = i;
        t += b[(i + 1) & 7];
    }
    return t;
}
int sub run_bv(int n) {
    int t = 0;
    buffer<int64> b = new buffer<int64>((1, 2, 3, 4, 5, 6, 7, 8));
    for (int i = 0; i < n; ++i) {
        buffer<int64> v = b.view(start: i & 3, count: 4);
        t += v.size();
    }
    return t;
}
int sub run_bvw(int n) {
    int t = 0;
    buffer<int64> b = new buffer<int64>((1, 2, 3, 4, 5, 6, 7, 8));
    for (int i = 0; i < n; ++i) {
        buffer<int64> v = b.view(start: i & 3, count: 4);
        v[i & 3] = i;
        t += v[0];
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "bw": run_bw(n); break;
    case "bv": run_bv(n); break;
    case "bvw": run_bvw(n); break;
}
