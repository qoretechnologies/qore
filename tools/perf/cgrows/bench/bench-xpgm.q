%modern
# calls into another Program (qore#8208): L=xfr (a reference to a function of one int parameter of another Program,
# from Program::getCallReference()), xcl (a closure of one int parameter that another Program created), xlc (a lent
# Program call: code restricted from external information calls a function of one int parameter of an unrestricted
# Program with Program::callFunction(), which records the call: qore#7678, qore#8690); N iterations.
# Compare with bench-funcref.q's fr and cl, the same calls within one Program
int sub f(int a) { return a + 1; }
int sub run_x(code<int(int)> c, int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += c(i);
    }
    return t;
}
Program p(PO_NEW_STYLE);
p.parse("int sub f(int a) { return a + 1; } code sub mk() { return int sub (int a) { return a + 1; }; }", "xpgm");
# the borrower of the lent calls, made only for xlc: a Program restricted from external information sets a flag of the
# process that calls through references and closures read, so xfr and xcl run without one, as before row xlc
# (its sum is not named t: the layouts of cgmin.sh add their statements after each "int t = 0;" of the script, so
# they do not reach its loop, which only the script and environment pads move)
Program sub lent_borrower() {
    Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    r.parse("int sub run(Program p, int n) { int sum = 0; for (int i = 0; i < n; ++i) { "
        + "sum += p.callFunction(\"f\", i); } return sum; }", "xpgm-lent");
    return r;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "xfr": run_x(p.getCallReference("f"), n); break;
    case "xcl": run_x(p.callFunction("mk"), n); break;
    case "xlc": lent_borrower().callFunction("run", p, n); break;
}
