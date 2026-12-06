%modern
# qore#7930 rows: N iterations of a foldl over an untyped list of 2000 elements (the iterator path of the fold), with
# no handler in the function: L=fu (foldl $1 + $2), L=fuc (foldl $1 + ($3 ?? 0) + $2), L=fuf (foldl f($1) + $2)
int sub f(int a) { return a; }
int sub run_fu(int n) {
    list l = range(1, 2000);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl $1 + $2, l;
    }
    return t;
}
int sub run_fuc(int n) {
    list l = range(1, 2000);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl $1 + ($3 ?? 0) + $2, l;
    }
    return t;
}
int sub run_fuf(int n) {
    list l = range(1, 2000);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl f($1) + $2, l;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "fu": run_fu(n); break;
    case "fuc": run_fuc(n); break;
    case "fuf": run_fuf(n); break;
}
