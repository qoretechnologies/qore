%modern
%requires CgRowMod
# module code loops (qore#5719): L=mf (a loop of a source module calling a function of the module), ms (a loop of the
# module calling a static method of the module), xf (a loop of the script calling a function of the module); N
# iterations; the module is bench/modules/CgRowMod.qm (see cgmin.sh)
int sub f(int a) { return a + 1; }
int sub run_mf(int n) {
    int t = 0;
    t += CgRowMod::loop_f(n);
    return t;
}
int sub run_ms(int n) {
    int t = 0;
    t += CgRowMod::loop_s(n);
    return t;
}
int sub run_xf(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += CgRowMod::f(i);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "mf": run_mf(n); break;
    case "ms": run_ms(n); break;
    case "xf": run_xf(n); break;
}
