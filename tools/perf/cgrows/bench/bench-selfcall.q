%modern
# unqualified self calls in a method (qore#8359): L=pi (a private:internal method on an object of the method's class),
# ps (the same on an object of a subclass, whose call target is checked), pv (a public method that the subclass does
# not override, on an object of the subclass, found by name); calls of a reference to a private:internal method of
# self on an object of a subclass (qore#8371): rp (an argument with a call, checked before and after it), rq (a plain
# argument); N iterations
class SB {
    private:internal int pin(int a) { return a + 1; }
    int pub(int a) { return a + 1; }
    int run_pin(int n) {
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += pin(i);
        }
        return t;
    }
    int run_ref_call_arg(int n) {
        code c = \pin();
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += c(f(i));
        }
        return t;
    }
    int run_ref(int n) {
        code c = \pin();
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += c(i);
        }
        return t;
    }
    int run_pub(int n) {
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += pub(i);
        }
        return t;
    }
}
class SD inherits SB {
}
int sub f(int a) { return a + 1; }
int n = ENV.N.toInt();
switch (ENV.L) {
    case "pi": (new SB()).run_pin(n); break;
    case "ps": (new SD()).run_pin(n); break;
    case "pv": (new SD()).run_pub(n); break;
    case "rp": (new SD()).run_ref_call_arg(n); break;
    case "rq": (new SD()).run_ref(n); break;
}
