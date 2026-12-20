%modern
# pseudo-method calls without arguments on untyped values (qore#7936): L=un (<string>::isEncodingValid() of an auto
# local), L=uz (<string>::size() of an auto local), L=uh (<hash>::empty() of an auto local), L=ut (typeCode() of an
# auto local); L=ua (<string>::substr() of an auto local: a call with an argument, which is not a call without
# arguments); N iterations
int sub f(int a) { return a; }
int sub run_un(int n) {
    auto s = "abc";
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += s.isEncodingValid() ? 1 : 0;
    }
    return t;
}
int sub run_uz(int n) {
    auto s = "abc";
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += s.size();
    }
    return t;
}
int sub run_uh(int n) {
    auto h = {"a": 1};
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += h.empty() ? 0 : 1;
    }
    return t;
}
int sub run_ut(int n) {
    auto v = 1;
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += v.typeCode();
    }
    return t;
}
int sub run_ua(int n) {
    auto s = "abc";
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += s.substr(1).size();
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "un": run_un(n); break;
    case "uz": run_uz(n); break;
    case "uh": run_uh(n); break;
    case "ut": run_ut(n); break;
    case "ua": run_ua(n); break;
}
