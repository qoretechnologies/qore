%modern
# implicit-argument loops whose expressions read the thread's implicit argument list ($2, which is NOTHING for map and
# select), so that each element pushes and pops a list of implicit arguments (qore#7917): L=mi (map of an int list),
# ms (map of a string list), si (select of an int list); N iterations over 4 elements
int sub f(int a) { return a + 1; }
int sub run_mi(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        t += (map ($1 + ($2 ?? 0)), l).size();
    }
    return t;
}
int sub run_ms(int n) {
    int t = 0;
    list<string> l = ("a", "b", "c", "d");
    for (int i = 0; i < n; ++i) {
        t += (map ($2 ?? $1), l).size();
    }
    return t;
}
int sub run_si(int n) {
    int t = 0;
    list<int> l = (1, 2, 3, 4);
    for (int i = 0; i < n; ++i) {
        t += (select l, ($2 ?? $1) > 2).size();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "mi": run_mi(n); break;
    case "ms": run_ms(n); break;
    case "si": run_si(n); break;
}
