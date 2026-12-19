%modern
# writes of a variable that a closure captured (qore#7937): L=cw (a closure writes its captured int in a loop; every
# write takes the variable's lock and, for a registered variable, the write check), cwf (the frame that created the
# captured int writes it in a loop, as the frame of a variable that a closure shares does), lw (control: the loop
# writes a plain local int); N iterations
# called by the dead statements that the row tool inserts
int sub f(int a) { return a; }
int sub run_cw(int n) {
    int t = 0;
    code<int(int)> c = int sub (int m) {
        for (int i = 0; i < m; ++i) {
            t = i;
        }
        return t;
    };
    return c(n);
}
int sub run_cwf(int n) {
    int t = 0;
    code<int()> c = int sub () { return t; };
    for (int i = 0; i < n; ++i) {
        t = i;
    }
    return c();
}
int sub run_lw(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t = i;
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "cw": run_cw(n); break;
    case "cwf": run_cwf(n); break;
    case "lw": run_lw(n); break;
}
