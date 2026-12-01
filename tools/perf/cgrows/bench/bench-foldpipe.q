%modern
# qore#7974 rows: N iterations of a foldl over a fused pipeline of 100 elements, with no handler in the function:
# L=pm (foldl $1 + $2 over a map), L=ps (over a select), L=pmi (over a map of an iterator), L=pmo (over a map of
# objects that gives objects), L=pso (over a select of objects, whose predicate checks the fold's element)
class V { public { int v; } constructor(int x) { v = x; } }
int sub f(int a) { return a; }
int sub run_pm(int n) {
    list<int> l = range(1, 100);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl $1 + $2, (map $1 * 2, l);
    }
    return t;
}
int sub run_ps(int n) {
    list<int> l = range(1, 100);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl $1 + $2, (select l, $1 > 1);
    }
    return t;
}
int sub run_pmi(int n) {
    list<int> l = range(1, 100);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += foldl $1 + $2, (map $1 * 2, new ListIterator(l));
    }
    return t;
}
int sub run_pmo(int n) {
    list<V> l = map new V($1), range(1, 100);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (foldl ($1.v > $2.v ? $1 : $2), (map new V($1.v), l)).v;
    }
    return t;
}
int sub run_pso(int n) {
    list<V> l = map new V($1), range(1, 100);
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += (foldl ($1.v > $2.v ? $1 : $2), (select l, $1.v > 1)).v;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pm": run_pm(n); break;
    case "ps": run_ps(n); break;
    case "pmi": run_pmi(n); break;
    case "pmo": run_pmo(n); break;
    case "pso": run_pso(n); break;
}
