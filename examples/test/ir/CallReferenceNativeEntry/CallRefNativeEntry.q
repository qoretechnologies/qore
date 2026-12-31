#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls through references to functions and static methods of the caller's Program reach the native fast entry of
# their JIT code (qore#5725): the runtime calls the call-reference adapter that the batch module that defines the
# fast entry emits next to it, when the reference and the call allow it, and takes the runtime's fast call or the
# generic call path otherwise; every case must give what the direct call gives.
#
# Prints a line for each case: its result if the calls through the reference gave what the direct calls give, or
# MISMATCH.  With the argument "report" (debug builds), it prints instead whether the calls through the reference took
# the native fast entry: dbg_function_reference_native_entry_calls() for references to functions,
# dbg_static_method_reference_native_entry_calls() for references to static methods; a counter that the library does
# not have counts nothing.

%modern
%no-child-restrictions
%requires ./CallRefNativeEntryModule.qm

const N = 200;

bool report = ARGV[0] == "report";

int sub f(int x) {
    return x + 1;
}

auto sub fu(auto x) {
    return x + 1;
}

float sub fkinds(float x, bool b) {
    return b ? x * 2.0 : x;
}

bool sub fbool(int x) {
    return x % 2 == 0;
}

string sub fstr(string s) {
    return s + "x";
}

int sub fhsize(hash<auto> h) {
    return h.size();
}

int sub fhcopy(hash<auto> h) {
    hash<auto!> local = h;
    local.x = "s";
    return local.size();
}

string sub fname(Base b) {
    return b.name();
}

int sub fsoft(softint x) {
    return x + 1;
}

int sub fsoftlist(softlist<auto> l) {
    return l.size();
}

string sub fopt(*int x) {
    return exists x ? "set" : "nothing";
}

string sub fauto(auto x) {
    return exists x ? "set" : "nothing";
}

int sub fref(reference<int> r) {
    r = r + 1;
    return r;
}

int sub fdef(int x, int y = 2) {
    return x + y;
}

int sub fthrow(int x) {
    throw "CALLREF-ERROR", sprintf("x=%d", x), x;
}

# the frames of the call stack from the callee's frame to the caller's
list<string> sub fstack(int x) {
    return map sprintf("%s:%s", $1.function, $1.type), get_thread_call_stack()[0..1];
}

# returns NOTHING for a negative argument, which the return type rejects
int sub fnothing(int x) {
    auto v = x < 0 ? NOTHING : x;
    return v;
}

class Base {
    string name() {
        return "base";
    }
}

class Sub inherits Base {
    string name() {
        return "sub";
    }
}

class C {
    private {
        static int sp = 100;
    }

    static int sm(int x) {
        return x + 1;
    }

    static auto smu(auto x) {
        return x + 1;
    }

    static float skinds(float x, bool b) {
        return b ? x * 2.0 : x;
    }

    # calls a private static method: runs in the context of its class
    static int sctx(int x) {
        return C::shelp(x);
    }

    private static int shelp(int x) {
        return x * 2;
    }

    static int shsize(hash<auto> h) {
        return h.size();
    }

    static string sname(Base b) {
        return b.name();
    }

    static int ssoft(softint x) {
        return x + 1;
    }

    static string sopt(*int x) {
        return exists x ? "set" : "nothing";
    }

    static int sthrow(int x) {
        throw "CALLREF-ERROR", sprintf("x=%d", x), x;
    }
}

# the counter of the native fast entry calls of a kind of reference
int sub counter(string kind) {
    if (!report || !Option::HAVE_LIBRARY_DEBUGGING) {
        return 0;
    }
    switch (kind) {
        case "function":
            return count_of("dbg_function_reference_native_entry_calls");
        case "static":
            return count_of("dbg_static_method_reference_native_entry_calls");
    }
    throw "BAD-KIND", kind;
}

int sub count_of(string func) {
    return exists_function(func) ? call_function(func) : 0;
}

#! the outcome of a call: its value, or its exception with the location where it was raised
auto sub outcome(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s (%s:%d)", ex.err, ex.desc, basename(ex.file), ex.line);
    }
}

#! runs a case: \a by_ref makes the calls through the reference, \a direct the same calls directly
/** \a by_ref runs twice: the first run compiles the functions of its calls in the JIT execution mode (a function
    whose first call runs a loop compiles itself while the loop runs, which goes on in the IR interpreter), the second
    makes the calls that the case checks
*/
sub run_case(string name, string kind, code by_ref, code direct) {
    outcome(by_ref);
    int before = counter(kind);
    auto r = outcome(by_ref);
    int calls = counter(kind) - before;
    auto d = outcome(direct);
    if (report) {
        printf("%s: %s\n", name, calls ? "native" : "other");
    } else if (r === d) {
        printf("%s: %y\n", name, r);
    } else {
        printf("%s: MISMATCH reference %y direct %y\n", name, r, d);
    }
}

#! calls the reference \a r with each argument list N times and returns the values of the last calls
list<auto> sub calls(code r, list<auto> args) {
    list<auto> rv;
    for (int i = 0; i < N; ++i) {
        rv = ();
        foreach list<auto> a in (args) {
            push rv, call_function_args(r, a);
        }
    }
    return rv;
}

#! the exception that a call raises, with its location
string sub ex_str(hash<ExceptionInfo> ex) {
    return sprintf("%s %y %s:%d", ex.err, ex.arg, basename(ex.file), ex.line);
}

# the loops make the calls through a reference that the function that creates it makes: the target is a callee of
# the function's batch, whose module defines its fast entry and its adapter
int sub loop_f(int n) { code r = \f(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub loop_fu(int n) { code r = \fu(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
float sub loop_fkinds(int n) {
    code r = \fkinds();
    float t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(1.5, i % 2 == 0);
    }
    return t;
}
int sub loop_fbool(int n) { code r = \fbool(); int t = 0; for (int i = 0; i < n; ++i) { if (r(i)) { ++t; } } return t; }
string sub loop_fstr(int n) { code r = \fstr(); string t; for (int i = 0; i < n; ++i) { t = r("a" + i); } return t; }
int sub loop_sm(int n) { code r = \C::sm(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub loop_smu(int n) { code r = \C::smu(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
float sub loop_skinds(int n) {
    code r = \C::skinds();
    float t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(1.5, i % 2 == 0);
    }
    return t;
}
int sub loop_sctx(int n) { code r = \C::sctx(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }

# the reference is made in one function and called in another
int sub loop_ref(code r, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub pass_f(int n) { return loop_ref(\f(), n); }

# exceptions of the callee, with their location
string sub throws_f() {
    code r = \fthrow();
    string s;
    for (int i = 0; i < N; ++i) {
        try { r(i); } catch (hash<ExceptionInfo> ex) { s = ex_str(ex); }
    }
    return s;
}
string sub throws_f_direct() {
    string s;
    for (int i = 0; i < N; ++i) {
        try { fthrow(i); } catch (hash<ExceptionInfo> ex) { s = ex_str(ex); }
    }
    return s;
}
string sub throws_s() {
    code r = \C::sthrow();
    string s;
    for (int i = 0; i < N; ++i) {
        try { r(i); } catch (hash<ExceptionInfo> ex) { s = ex_str(ex); }
    }
    return s;
}
string sub throws_s_direct() {
    string s;
    for (int i = 0; i < N; ++i) {
        try { C::sthrow(i); } catch (hash<ExceptionInfo> ex) { s = ex_str(ex); }
    }
    return s;
}

# the call stack of the callee
list<string> sub stack_f() { code r = \fstack(); list<string> l; for (int i = 0; i < N; ++i) { l = r(i); } return l; }

# a NOTHING return that the return type rejects: the error of the callee's return, raised by the native fast entry
string sub nothing_f() {
    code r = \fnothing();
    int t = 0;
    for (int i = 0; i < N; ++i) {
        t += r(i);
    }
    try {
        r(-1);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%d %s", t, ex.err);
    }
}
string sub nothing_f_direct() {
    int t = 0;
    for (int i = 0; i < N; ++i) {
        t += fnothing(i);
    }
    try {
        fnothing(-1);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%d %s", t, ex.err);
    }
}

#! makes N calls through \a r with the argument \a a in a function that creates no reference
auto sub callN(code r, auto a) {
    auto v;
    for (int i = 0; i < N; ++i) {
        v = r(a);
    }
    return v;
}

#! makes N calls through \a r with a reference to the lvalue of \a v
int sub call_refN(code r, reference<int> v) {
    for (int i = 0; i < N; ++i) {
        r(\v);
    }
    return v;
}

# the references of the negative cases are made in a function that makes them in its body, so that their targets are
# callees of its batch with fast entries and adapters: only the arguments decide
auto sub neg_f(string which, auto a) {
    switch (which) {
        case "fhsize": { code r = \fhsize(); return callN(r, a); }
        case "fhcopy": { code r = \fhcopy(); return callN(r, a); }
        case "fname": { code r = \fname(); return callN(r, a); }
        case "fsoft": { code r = \fsoft(); return callN(r, a); }
        case "fsoftlist": { code r = \fsoftlist(); return callN(r, a); }
        case "fopt": { code r = \fopt(); return callN(r, a); }
        case "fauto": { code r = \fauto(); return callN(r, a); }
        case "fdef": { code r = \fdef(); return callN(r, a); }
        case "shsize": { code r = \C::shsize(); return callN(r, a); }
        case "sname": { code r = \C::sname(); return callN(r, a); }
        case "ssoft": { code r = \C::ssoft(); return callN(r, a); }
        case "sopt": { code r = \C::sopt(); return callN(r, a); }
    }
    throw "BAD-CASE", which;
}

int sub neg_fref() {
    code r = \fref();
    int v = 1;
    return call_refN(r, \v);
}

int sub neg_fref_direct() {
    int v = 1;
    for (int i = 0; i < N; ++i) {
        fref(\v);
    }
    return v;
}

# admitted: the calls take the native fast entry in the JIT execution mode
run_case("function, typed", "function", int sub () { return loop_f(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += f(i); } return t; });
run_case("function, untyped", "function", int sub () { return loop_fu(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += fu(i); } return t; });
run_case("function, float and bool arguments", "function", float sub () { return loop_fkinds(N); },
    float sub () { float t = 0; for (int i = 0; i < N; ++i) { t += fkinds(1.5, i % 2 == 0); } return t; });
run_case("function, bool return", "function", int sub () { return loop_fbool(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { if (fbool(i)) { ++t; } } return t; });
run_case("function, string temporaries", "function", string sub () { return loop_fstr(N); },
    string sub () { string t; for (int i = 0; i < N; ++i) { t = fstr("a" + i); } return t; });
run_case("function, reference made in another function", "function", int sub () { return pass_f(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += f(i); } return t; });
run_case("function, exception", "function", string sub () { return throws_f(); },
    string sub () { return throws_f_direct(); });
run_case("function, call stack", "function", list<string> sub () { return stack_f(); },
    list<string> sub () { list<string> l; for (int i = 0; i < N; ++i) { l = fstack(i); } return l; });
run_case("function, NOTHING return", "function", string sub () { return nothing_f(); },
    string sub () { return nothing_f_direct(); });
run_case("static method, typed", "static", int sub () { return loop_sm(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::sm(i); } return t; });
run_case("static method, untyped", "static", int sub () { return loop_smu(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::smu(i); } return t; });
run_case("static method, float and bool arguments", "static", float sub () { return loop_skinds(N); },
    float sub () { float t = 0; for (int i = 0; i < N; ++i) { t += C::skinds(1.5, i % 2 == 0); } return t; });
run_case("static method, class context", "static", int sub () { return loop_sctx(N); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::sctx(i); } return t; });
run_case("static method, exception", "static", string sub () { return throws_s(); },
    string sub () { return throws_s_direct(); });

# arguments that need binding, which the native fast entry does not do: another call path
{
    hash<string, int> h = {"a": 1};
    run_case("function, narrowed container", "function", int sub () { return neg_f("fhcopy", h) + h.size(); },
        int sub () { return fhcopy(h) + h.size(); });
    run_case("function, narrowed container, size", "function", int sub () { return neg_f("fhsize", h); },
        int sub () { return fhsize(h); });
    run_case("static method, narrowed container", "static", int sub () { return neg_f("shsize", h); },
        int sub () { return C::shsize(h); });
}
{
    Sub s();
    run_case("function, subclass object", "function", string sub () { return neg_f("fname", s); },
        string sub () { return fname(s); });
    run_case("static method, subclass object", "static", string sub () { return neg_f("sname", s); },
        string sub () { return C::sname(s); });
}
run_case("function, softint", "function", int sub () { return neg_f("fsoft", "5"); },
    int sub () { return fsoft("5"); });
run_case("static method, softint", "static", int sub () { return neg_f("ssoft", "5"); },
    int sub () { return C::ssoft("5"); });
run_case("function, softlist", "function", int sub () { return neg_f("fsoftlist", 1); },
    int sub () { return fsoftlist(1); });
run_case("function, *int given NOTHING", "function", string sub () { return neg_f("fopt", NOTHING); },
    string sub () { return fopt(NOTHING); });
run_case("static method, *int given NOTHING", "static", string sub () { return neg_f("sopt", NOTHING); },
    string sub () { return C::sopt(NOTHING); });
run_case("function, auto given NOTHING", "function", string sub () { return neg_f("fauto", NOTHING); },
    string sub () { return fauto(NOTHING); });
run_case("function, reference parameter", "function", int sub () { return neg_fref(); },
    int sub () { return neg_fref_direct(); });
run_case("function, default argument", "function", int sub () { return neg_f("fdef", 1); },
    int sub () { return fdef(1); });

# a function of a module, which runs in the module's Program: the runtime's fast call, not the native fast entry
run_case("module function", "function", int sub () {
        code r = \CallRefNativeEntryModule::f();
        int t = 0;
        for (int i = 0; i < N; ++i) { t += r(i); }
        return t;
    }, int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += CallRefNativeEntryModule::f(i); } return t; });

const OptionsCallee = "%modern
int sub h(int x) { return x + 1; }
";
const OptionsCaller = "%modern
int sub run(int n) { code r = \\h(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub direct(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += h(i); } return t; }
";
# the parse options of the Program change after the calling and the called code were parsed: both run with the same ones
{
    Program p(PO_NEW_STYLE);
    p.parse(OptionsCallee + OptionsCaller, "options");
    p.setParseOptions(PO_ALLOW_STATEMENT_NO_EFFECT);
    run_case("function, parse options of the Program changed", "function",
        int sub () { return p.callFunction("run", N); }, int sub () { return p.callFunction("direct", N); });
}
# the body of the function was parsed with other parse options than the code that calls it
{
    Program p(PO_NEW_STYLE);
    p.parsePending(OptionsCallee, "callee");
    p.setParseOptions(PO_ALLOW_STATEMENT_NO_EFFECT);
    p.parsePending(OptionsCaller, "caller");
    p.parseCommit();
    run_case("function, body parse options differ", "function", int sub () { return p.callFunction("run", N); },
        int sub () { return p.callFunction("direct", N); });
}

# the Program has a thread entry handler: a thread that calls the reference runs it once, before the call
const HandlerSource = "%modern
int sub add(int x) { return x + 1; }
int sub loop_ref(int n) { code r = \\add(); int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub run(int n) {
    Qore::Thread::Queue q();
    background sub () { q.push(loop_ref(n)); }();
    return q.get();
}
int sub direct(int n) {
    Qore::Thread::Queue q();
    background sub () { int t = 0; for (int i = 0; i < n; ++i) { t += add(i); } q.push(t); }();
    return q.get();
}
";
string sub with_handler(string func) {
    Program p(PO_NEW_STYLE);
    p.parse(HandlerSource, "handler");
    Queue log();
    p.setThreadEntryHandler(sub () { log.push(1); });
    # the first call compiles the function in the JIT execution modes
    p.callFunction("loop_ref", N);
    int t = p.callFunction(func, N);
    return sprintf("%d handled %d", t, log.size());
}
run_case("function, thread entry handler", "function", string sub () { return with_handler("run"); },
    string sub () { return with_handler("direct"); });

# the native code of the callee was removed: the call made next takes the runtime's fast call (which compiles it
# again); not in a program compiled with qcc (CALLREF_NATIVE_ENTRY_AOT), whose functions have AOT code, which the debug
# function does not remove.  Each of the two runs of the case has a function of its own: a function that is compiled
# again after its code was removed is compiled alone, without the entry for calls through references
int sub fdrop1(int x) {
    return x + 1;
}
int sub fdrop2(int x) {
    return x + 1;
}
int sub loop_fdrop1(int n) {
    code r = \fdrop1();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int sub loop_fdrop2(int n) {
    code r = \fdrop2();
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
int drop_runs = 0;
if (exists_function("dbg_jit_drop_native_code")) {
    run_case("function, native code removed", "function", int sub () {
            bool first = !drop_runs++;
            int t = first ? loop_fdrop1(N) : loop_fdrop2(N);
            if (!ENV.CALLREF_NATIVE_ENTRY_AOT) {
                call_function("dbg_jit_drop_native_code", first ? \fdrop1() : \fdrop2());
            }
            int before = counter("function");
            t += first ? loop_fdrop1(1) : loop_fdrop2(1);
            return counter("function") == before ? t : -1;
        }, int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += f(i); } return t + 1; });
}
