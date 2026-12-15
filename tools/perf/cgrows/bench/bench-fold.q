%modern
# fold loops (qore#8367): L=fs (foldl sum), L=fp (foldl product), L=fn (foldl min), L=fx (foldl max), L=fr (foldr
# sum), L=ms (foldl sum of a map of the list, fused); N iterations of a fold over a list<int> of 4 elements whose
# result needs fewer than 48 bits, the common case; the first element changes in each iteration, so that the fold
# cannot be hoisted out of the loop
int sub f(int a) { return a; }
int sub run_fs(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldl $1 + $2, l;
    }
    return t;
}
int sub run_fp(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldl $1 * $2, l;
    }
    return t;
}
int sub run_fn(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldl min($1, $2), l;
    }
    return t;
}
int sub run_fx(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldl max($1, $2), l;
    }
    return t;
}
int sub run_fr(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldr $1 + $2, l;
    }
    return t;
}
int sub run_ms(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        l[0] = i & 7;
        t += foldl $1 + $2, (map $1 * 2, l);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "fs": run_fs(n); break;
    case "fp": run_fp(n); break;
    case "fn": run_fn(n); break;
    case "fx": run_fx(n); break;
    case "fr": run_fr(n); break;
    case "ms": run_ms(n); break;
}
