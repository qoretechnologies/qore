%modern
# Context correctness, nested receiver restoration, exceptions, Program/restrictions, deleted-Program refusal,
# and temporary-release-order regression for final static owning calls (qore#7043).

class Tracer {
    private {
        string tag;
        bool fail;
    }
    constructor(string tag, bool fail = False) {
        self.tag = tag;
        self.fail = fail;
    }
    destructor() {
        printf("dtor %s\n", tag);
        if (fail) {
            throw "DTOR-ERR", tag;
        }
    }
}

class SilentTracer {
    private {
        int id;
    }
    constructor(int id = 0) {
        self.id = id;
    }
    destructor() {
        id = -1;
    }
}

auto sub get_auto_val() {
    return 1;
}

class Box<T> {
    private {
        T val;
    }
    constructor(T v) {
        val = v;
    }
    int consume(list<auto> l) {
        l = ();
        return int(val) + 1;
    }
    int consumeBeside(any a, list<auto> l) {
        l = ();
        return int(val) + 1;
    }
}

# has a proven type, so that the calls with it hand their temporaries over to the fast entry of the callee: the type of
# a list expression is not proven when the code is compiled, and a call that gives one to a parameter with a declared
# type binds its arguments
const list<auto> KL = (1, 2);

final class FinalStatic {
    # Context-unobservable body: only assigns empty list to list<auto> param and returns scalar.
    static int sf(list<auto> l, int i) {
        l = ();
        return i + 10;
    }

    static int hsf(any a, list<auto> l, int i) {
        l = ();
        return i + 10;
    }

    # Single-param varargs context-unobservable body (used to test extra-arg guard).
    static int sf1(list<auto> l, ...) {
        l = ();
        return 7;
    }

    # Throwing body (division by zero) - must NOT omit method context.
    static int sf_div(list<auto> l, int x) {
        l = ();
        return 100 / x;
    }

    static int hsf_div(any a, list<auto> l, int x) {
        l = ();
        return 100 / x;
    }

    # Context-observing body (reads parse options) - must NOT omit method context.
    static int sf_po(list<auto> l) {
        l = ();
        return (get_parse_options() & PO_NO_FILESYSTEM) ? 1 : 0;
    }

    static int hsf_po(any a, list<auto> l) {
        l = ();
        return (get_parse_options() & PO_NO_FILESYSTEM) ? 1 : 0;
    }

    # Explicitly throwing body after releasing parameter.
    static int sf_throw(list<auto> l) {
        l = ();
        printf("sf_throw released\n");
        throw "SF-THROW", "boom";
    }

    static int hsf_throw(any a, list<auto> l) {
        l = ();
        printf("sf_throw released\n");
        throw "SF-THROW", "boom";
    }
}

class Invoker {
    private {
        string name;
    }
    constructor(string name) {
        self.name = name;
    }

    string testScalarCall(int i) {
        int r = FinalStatic::sf((i, 1), i);
        return sprintf("%s:%d", name, r);
    }

    string testObjectCall() {
        int r = FinalStatic::sf((0, new Tracer("obj-normal")), 5);
        return sprintf("%s:%d", name, r);
    }

    string testObjectDtorThrow() {
        try {
            FinalStatic::sf((0, new Tracer("obj-throw", True)), 5);
            return "no-throw";
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s:%s", name, ex.err, ex.desc);
        }
    }

    string testBodyThrow() {
        try {
            FinalStatic::sf_throw((0, new Tracer("body-throw")));
            return "no-throw";
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s:%s", name, ex.err, ex.desc);
        }
    }

    string testDivThrow(int x) {
        try {
            int r = FinalStatic::sf_div((x, 2), x);
            return sprintf("%s:%d", name, r);
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s", name, ex.err);
        }
    }

    string testExtraArg() {
        int r = FinalStatic::sf1((1, 2), new Tracer("extra-arg"));
        return sprintf("%s:%d", name, r);
    }

    string testParseOptions(int x) {
        int r = FinalStatic::sf_po((x, 2));
        return sprintf("%s:po=%d", name, r);
    }

    string testAutoElemCall() {
        int r = FinalStatic::sf((0, get_auto_val()), 6);
        return sprintf("%s:%d", name, r);
    }

    string handOverScalar(int i) {
        int r = FinalStatic::hsf((i, 1), KL, i);
        return sprintf("%s:%d", name, r);
    }

    string handOverObject(int i) {
        int r = FinalStatic::hsf((0, new Tracer("hand-over")), KL, i);
        return sprintf("%s:%d", name, r);
    }

    string handOverObjectDtorThrow(int i) {
        try {
            FinalStatic::hsf((0, new Tracer("hand-over-throw", True)), KL, i);
            return "no-throw";
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s:%s", name, ex.err, ex.desc);
        }
    }

    string handOverBodyThrow() {
        try {
            FinalStatic::hsf_throw((0, new Tracer("hand-over-body")), KL);
            return "no-throw";
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s:%s", name, ex.err, ex.desc);
        }
    }

    string handOverDivThrow(int x) {
        try {
            int r = FinalStatic::hsf_div((x, 2), KL, x);
            return sprintf("%s:%d", name, r);
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:caught:%s", name, ex.err);
        }
    }

    string handOverParseOptions(int x) {
        int r = FinalStatic::hsf_po((x, 2), KL);
        return sprintf("%s:po=%d", name, r);
    }

    string handOverAutoElem(int i) {
        int r = FinalStatic::hsf((0, get_auto_val()), KL, i);
        return sprintf("%s:%d", name, r);
    }
}

string sub testParameterizedReceiver() {
    Box<int> b(40);
    int r1 = b.consume((0, new Tracer("param-recv")));
    Box<auto> bu(40);
    int r2 = bu.consume((0, new Tracer("param-recv-unsafe")));
    return sprintf("%d:%d", r1, r2);
}

string sub handOverParameterizedReceiver() {
    Box<int> b(40);
    int r1 = b.consumeBeside((0, new Tracer("hand-over-recv")), KL);
    Box<auto> bu(40);
    int r2 = bu.consumeBeside((0, new Tracer("hand-over-recv-unsafe")), KL);
    return sprintf("%d:%d", r1, r2);
}

string sub testThreads() {
    int nthreads = 4;
    int iters = 100;
    Counter c(nthreads);
    Mutex m();
    list<int> results = ();
    for (int t = 0; t < nthreads; ++t) {
        int tid = t;
        background sub () {
            on_exit c.dec();
            Box<int> b(tid);
            int sum = 0;
            for (int i = 0; i < iters; ++i) {
                sum += FinalStatic::sf((i, 1), i);
                sum += FinalStatic::hsf((i, 1), KL, i);
                sum += FinalStatic::hsf((0, new SilentTracer(i)), KL, i);
                sum += b.consumeBeside((0, new SilentTracer(i)), KL);
                sum += FinalStatic::sf((0, new SilentTracer(i)), 1);
                sum += b.consume((0, new SilentTracer(i)));
            }
            AutoLock al(m);
            results += sum;
        }();
    }
    c.waitForZero();
    results = sort(results);
    return sprintf("%s", (map string($1), results).join(","));
}

# Cross-Program restriction & deleted-Program refusal probes
sub testPrograms() {
    # 1. Restricted child Program (PO_NO_FILESYSTEM): static owning method runs with child's restrictions
    Program rp(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_FILESYSTEM);
    rp.parse("
        final class Restricted {
            static int check(list<auto> l) {
                l = ();
                return (get_parse_options() & PO_NO_FILESYSTEM) ? 1 : 0;
            }
            static int probeFs(list<auto> l) {
                l = ();
                return call_function('is_dir', '/') ? 1 : 0;
            }
        }
        int sub run_check() {
            return Restricted::check((1, 2));
        }
        string sub run_fs() {
            try {
                Restricted::probeFs((1, 2));
                return 'allowed';
            } catch (hash<ExceptionInfo> ex) {
                return ex.err;
            }
        }
    ", "restricted");
    printf("restricted-po=%d\n", rp.callFunction("run_check"));
    printf("restricted-fs=%s\n", rp.callFunction("run_fs"));

    # 2. Deleted-Program refusal: export a closure calling a static owning method, delete the Program, invoke
    Program dp(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
    dp.parse("
        final class Doomed {
            static int sf(list<auto> l, int i) {
                l = ();
                return i + 1;
            }
        }
        code sub make_cb() {
            return int sub () {
                return Doomed::sf((1, 2), 41);
            };
        }
    ", "doomed");
    code cb = dp.callFunction("make_cb");
    printf("before-del=%d\n", cb());
    delete dp;
    try {
        cb();
        printf("after-del=allowed\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("after-del=%s\n", ex.err);
    }
}

Invoker inv("inv1");
printf("scalar=%s\n", inv.testScalarCall(4));
printf("obj=%s\n", inv.testObjectCall());
printf("obj-throw=%s\n", inv.testObjectDtorThrow());
printf("body-throw=%s\n", inv.testBodyThrow());
printf("div-ok=%s\n", inv.testDivThrow(5));
printf("div-zero=%s\n", inv.testDivThrow(0));
printf("extra=%s\n", inv.testExtraArg());
printf("po=%s\n", inv.testParseOptions(1));
printf("auto-elem=%s\n", inv.testAutoElemCall());
printf("param-recv=%s\n", testParameterizedReceiver());
printf("threads=%s\n", testThreads());
testPrograms();
printf("hand-over scalar=%s\n", inv.handOverScalar(4));
printf("hand-over obj=%s\n", inv.handOverObject(5));
printf("hand-over obj-throw=%s\n", inv.handOverObjectDtorThrow(5));
printf("hand-over body-throw=%s\n", inv.handOverBodyThrow());
printf("hand-over div-ok=%s\n", inv.handOverDivThrow(5));
printf("hand-over div-zero=%s\n", inv.handOverDivThrow(0));
printf("hand-over po=%s\n", inv.handOverParseOptions(1));
printf("hand-over auto-elem=%s\n", inv.handOverAutoElem(6));
printf("hand-over param-recv=%s\n", handOverParameterizedReceiver());
