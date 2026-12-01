%modern
# qore#8050 rows: N iterations of a fold over 8 objects whose expression reads the accumulator and the element
# through Phis: L=fpi (foldl over an iterator, no handler), L=fph (the same in a try block), L=fpl (foldl over an
# untyped list), L=frh (foldr over a list in a try block), L=fpp (foldl over a select of an iterator)
class V { public { int v; } constructor(int x) { v = x; } }
int sub f(int a) { return a; }
int sub run_fpi(int n) {
    list<V> l = map new V($1), range(1, 8);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (foldl new V(($3 ?? $1).v + ($3 ?? $2).v), new ListIterator(l)).v;
    }
    return t;
}
int sub run_fph(int n) {
    list<V> l = map new V($1), range(1, 8);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        try {
            t += (foldl new V(($3 ?? $1).v + ($3 ?? $2).v), new ListIterator(l)).v;
        } catch (hash<ExceptionInfo> ex) {
            t = 0;
        }
    }
    return t;
}
int sub run_fpl(int n) {
    list l = map new V($1), range(1, 8);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (foldl new V(($3 ?? $1).v + ($3 ?? $2).v), l).v;
    }
    return t;
}
int sub run_frh(int n) {
    list l = map new V($1), range(1, 8);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        try {
            t += (foldr new V(($3 ?? $1).v + ($3 ?? $2).v), l).v;
        } catch (hash<ExceptionInfo> ex) {
            t = 0;
        }
    }
    return t;
}
int sub run_fpp(int n) {
    list<V> l = map new V($1), range(1, 8);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (foldl new V(($3 ?? $1).v + ($3 ?? $2).v), (select new ListIterator(l), $1.v > 0)).v;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "fpi": run_fpi(n); break;
    case "fph": run_fph(n); break;
    case "fpl": run_fpl(n); break;
    case "frh": run_frh(n); break;
    case "fpp": run_fpp(n); break;
}
