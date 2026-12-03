%modern
# file policy checks of code that no sandbox governs (qore#6942): L=fo (File open and close), st (hstat() of a file),
# di (Dir chdir() and listFiles()); fos, sts and dis: the same after a sandbox is attached to another Program, so that
# sandboxed code exists in the process; the file is the script itself and the directory its own (the same files in
# both runs of a row); N iterations
int sub f(int a) { return a; }
string path = get_script_path();
string dir = get_script_dir();
int sub run_fo(int n) { int t = 0; for (int i = 0; i < n; ++i) { File fl(); fl.open2(path); fl.close(); t += i; } return t; }
int sub run_st(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += hstat(path).size; } return t; }
int sub run_di(int n) { int t = 0; for (int i = 0; i < n; ++i) { Dir d(); d.chdir(dir); t += d.listFiles().size(); } return t; }
# attaches a sandbox to another Program
Program sub sandbox() {
    Program p();
    p.setSandboxManager(new SandboxManager());
    return p;
}
int n = ENV.N.toInt();
Program sp;
switch (ENV.L) {
    case "fo": run_fo(n); break;
    case "st": run_st(n); break;
    case "di": run_di(n); break;
    case "fos": sp = sandbox(); run_fo(n); break;
    case "sts": sp = sandbox(); run_st(n); break;
    case "dis": sp = sandbox(); run_di(n); break;
}
