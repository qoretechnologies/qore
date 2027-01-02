#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls through references to untyped functions, to static methods and bound to an object and its method (qore#5725):
# the compiled execution modes make such a call without the generic call path when the reference and the call allow
# it, as a direct call of the function or method makes it, and through the generic call path otherwise; every case
# must give what the direct call gives.
#
# Prints a line for each case: its result if the call through the reference gave what the direct call gives, or
# MISMATCH.  With the argument "report" (debug builds), it prints instead whether the calls through the reference took
# the fast path: dbg_function_reference_fast_calls() and dbg_function_reference_native_calls() for references to
# functions, dbg_static_method_reference_fast_calls() for references to static methods, dbg_method_reference_fast_calls()
# for references bound to objects; a counter that the library does not have counts nothing.

%modern
%no-child-restrictions
%requires ./CallRefAdmissionModule.qm

const N = 200;

bool report = ARGV[0] == "report";

int sub f(int x) {
    return x + 1;
}

auto sub fu(auto x) {
    return x + 1;
}

# called only by the cases of a first call through a reference (see below)
auto sub fu1(auto x) {
    return x + 1;
}

auto sub ftype(auto v) {
    return v.fullType();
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
    public {
        int k = 3;
    }

    private {
        int p = 10;
        static int sp = 100;
    }

    static int sm(int x) {
        return x + 1;
    }

    static auto smu(auto x) {
        return x + 1;
    }

    # called only by the cases of a first call through a reference
    static auto smu1(auto x) {
        return x + 1;
    }

    static auto stype(auto v) {
        return v.fullType();
    }

    # reads a private static member and calls a private static method: runs in the context of its class
    static int sctx(int x) {
        return C::sp + C::shelp(x);
    }

    private static int shelp(int x) {
        return x * 2;
    }

    static int shcopy(hash<auto> h) {
        hash<auto!> local = h;
        local.x = "s";
        return local.size();
    }

    static string sname(Base b) {
        return b.name();
    }

    static int ssoft(softint x) {
        return x + 1;
    }

    static int ssoftlist(softlist<auto> l) {
        return l.size();
    }

    static string sopt(*int x) {
        return exists x ? "set" : "nothing";
    }

    static string sauto(auto x) {
        return exists x ? "set" : "nothing";
    }

    static int sref(reference<int> r) {
        r = r + 1;
        return r;
    }

    synchronized static int ssync(int x) {
        return x + 1;
    }

    static int sdef(int x, int y = 2) {
        return x + y;
    }

    static int sthrow(int x) {
        throw "CALLREF-ERROR", sprintf("x=%d", x), x;
    }

    int m(int x) {
        return x + 1;
    }

    auto mu(auto x) {
        return x + 1;
    }

    # called only by the cases of a first call through a reference
    auto mu1(auto x) {
        return x + 1;
    }

    auto mtype(auto v) {
        return v.fullType();
    }

    # reads a member and a private member of self and calls a private method of self
    int mctx(int x) {
        return k + p + help(x);
    }

    private int help(int x) {
        return x * 2;
    }

    int mhcopy(hash<auto> h) {
        hash<auto!> local = h;
        local.x = "s";
        return local.size();
    }

    string mname(Base b) {
        return b.name();
    }

    int msoft(softint x) {
        return x + 1;
    }

    int msoftlist(softlist<auto> l) {
        return l.size();
    }

    string mopt(*int x) {
        return exists x ? "set" : "nothing";
    }

    string mauto(auto x) {
        return exists x ? "set" : "nothing";
    }

    int mref(reference<int> r) {
        r = r + 1;
        return r;
    }

    synchronized int msync(int x) {
        return x + 1;
    }

    int mdef(int x, int y = 2) {
        return x + y;
    }

    int mthrow(int x) {
        throw "CALLREF-ERROR", sprintf("x=%d", x), x;
    }

    private int pm(int x) {
        return x + p;
    }

    # calls a method of its own object through a reference: the object is the thread's current object
    int selfLoop(int n) {
        code r = \self.mctx();
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += r(i);
        }
        return t;
    }

    int selfLoopDirect(int n) {
        int t = 0;
        for (int i = 0; i < n; ++i) {
            t += mctx(i);
        }
        return t;
    }

    # a reference to a private method made in the class, which a call from outside the class can call
    static code mkPrivRef(C o) {
        return \o.pm();
    }

    static int callPm(C o, int x) {
        return o.pm(x);
    }
}

class G<T> {
    static int gs(int x) {
        return x + 1;
    }

    int gm(int x) {
        return x + 1;
    }
}

# a class that inherits a specialization of a generic class: a static method called through it binds the type
# parameters of the specialization (qore#6285)
class GI inherits G<int> {
}

# the counter of the fast calls of a kind of reference
int sub counter(string kind) {
    if (!report || !Option::HAVE_LIBRARY_DEBUGGING) {
        return 0;
    }
    switch (kind) {
        case "function":
            return count_of("dbg_function_reference_fast_calls") + count_of("dbg_function_reference_native_calls");
        case "static":
            return count_of("dbg_static_method_reference_fast_calls");
        case "method":
            return count_of("dbg_method_reference_fast_calls");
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
sub run_case(string name, string kind, code by_ref, code direct) {
    int before = counter(kind);
    auto r = outcome(by_ref);
    int calls = counter(kind) - before;
    auto d = outcome(direct);
    if (report) {
        printf("%s: %s\n", name, calls ? "fast" : "generic");
    } else if (r === d) {
        printf("%s: %y\n", name, r);
    } else {
        printf("%s: MISMATCH reference %y direct %y\n", name, r, d);
    }
}

int sub loop(code r, int n = N) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}

#! calls \a r with each value N times and returns the values of the last calls
list<auto> sub types(code r, list<auto> vals) {
    list<auto> rv;
    for (int i = 0; i < N; ++i) {
        rv = ();
        foreach auto v in (vals) {
            push rv, r(v);
        }
    }
    return rv;
}

#! the exception that a call raises, with its location
string sub ex_str(hash<ExceptionInfo> ex) {
    return sprintf("%s %y %s:%d", ex.err, ex.arg, basename(ex.file), ex.line);
}

#! calls \a r N times, which raises an exception each time, and returns the last one
string sub throws(code r) {
    string s;
    for (int i = 0; i < N; ++i) {
        try {
            r(i);
        } catch (hash<ExceptionInfo> ex) {
            s = ex_str(ex);
        }
    }
    return s;
}

#! throws() with direct calls of C::sthrow()
string sub throws_static() {
    string s;
    for (int i = 0; i < N; ++i) {
        try {
            C::sthrow(i);
        } catch (hash<ExceptionInfo> ex) {
            s = ex_str(ex);
        }
    }
    return s;
}

#! throws() with direct calls of C::mthrow()
string sub throws_bound(C obj) {
    string s;
    for (int i = 0; i < N; ++i) {
        try {
            obj.mthrow(i);
        } catch (hash<ExceptionInfo> ex) {
            s = ex_str(ex);
        }
    }
    return s;
}

#! makes one call through \a r with the argument \a a, in a function (a call made in a closure's own body takes another
#! path)
auto sub call1(code r, auto a) {
    return r(a);
}

#! makes one call through \a r with a reference to the lvalue of \a v
auto sub call_ref1(code r, reference<int> v) {
    return r(\v);
}

#! makes one call through \a r with the argument \a a, and returns the error of its exception
string sub call_err(code r, auto a) {
    try {
        r(a);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

C o();

# admitted: the calls take the fast path in the compiled execution modes
run_case("function, typed", "function", int sub () { return loop(\f()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += f(i); } return t; });
run_case("function, untyped", "function", int sub () { return loop(\fu()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += fu(i); } return t; });
run_case("module function, typed", "function", int sub () { return loop(\CallRefAdmissionModule::f()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += CallRefAdmissionModule::f(i); } return t; });
run_case("module function, untyped", "function", int sub () { return loop(\CallRefAdmissionModule::fu()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += CallRefAdmissionModule::fu(i); } return t; });
run_case("static method, typed", "static", int sub () { return loop(\C::sm()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::sm(i); } return t; });
run_case("static method, untyped", "static", int sub () { return loop(\C::smu()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::smu(i); } return t; });
run_case("bound method, typed", "method", int sub () { return loop(\o.m()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += o.m(i); } return t; });
run_case("bound method, untyped", "method", int sub () { return loop(\o.mu()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += o.mu(i); } return t; });

# an untyped parameter keeps the complex type of the value
{
    hash<string, int> h = {"a": 1};
    list<int> l = (1, 2);
    list<auto> vals = (h, l, o);
    run_case("function, untyped, typed containers", "function", list<auto> sub () { return types(\ftype(), vals); },
        list<auto> sub () { return map ftype($1), vals; });
    run_case("static method, untyped, typed containers", "static",
        list<auto> sub () { return types(\C::stype(), vals); },
        list<auto> sub () { return map C::stype($1), vals; });
    run_case("bound method, untyped, typed containers", "method", list<auto> sub () { return types(\o.mtype(), vals); },
        list<auto> sub () { return map o.mtype($1), vals; });
}

# the context of the class, and of the object
run_case("static method, class context", "static", int sub () { return loop(\C::sctx()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::sctx(i); } return t; });
run_case("bound method, object context", "method", int sub () { return loop(\o.mctx()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += o.mctx(i); } return t; });

# a reference to a method of the object whose method makes the calls
run_case("bound method, current object", "method", int sub () { return o.selfLoop(N); },
    int sub () { return o.selfLoopDirect(N); });

# exceptions raised by the callee, with their location
run_case("static method, exception", "static", string sub () { return throws(\C::sthrow()); },
    string sub () { return throws_static(); });
run_case("bound method, exception", "method", string sub () { return throws(\o.mthrow()); },
    string sub () { return throws_bound(o); });

# the first call of a callee that has no native code yet: with --exec-mode=jit, which compiles a function on its first
# call, it takes the generic call path, which runs the call on the IR tier and compiles the callee when it returns, as
# it made every such call before qore#5725 (a debugger that attaches while the call runs finds an IR frame); the
# second call then takes the fast path, to the native code; the IR mode and the IR tier, which compile nothing, and
# compiled programs, whose callees have their native code, take the fast path for both calls.  The references are made
# here and not in the closures of the first calls: a closure is compiled on its own first call too, and the functions
# and static methods that its code names are compiled with it
code first_function = \fu1();
code first_static = \C::smu1();
run_case("function, untyped, first call", "function", int sub () { return call1(first_function, 1); },
    int sub () { return fu1(1); });
run_case("function, untyped, second call", "function", int sub () { return call1(\fu1(), 2); },
    int sub () { return fu1(2); });
run_case("static method, untyped, first call", "static", int sub () { return call1(first_static, 1); },
    int sub () { return C::smu1(1); });
run_case("static method, untyped, second call", "static", int sub () { return call1(\C::smu1(), 2); },
    int sub () { return C::smu1(2); });
run_case("bound method, untyped, first call", "method", int sub () { return call1(\o.mu1(), 1); },
    int sub () { return o.mu1(1); });
run_case("bound method, untyped, second call", "method", int sub () { return call1(\o.mu1(), 2); },
    int sub () { return o.mu1(2); });

# arguments that need binding: the call takes the generic call path; the same calls of a function, through call1(),
# take the fast path when the arguments need no binding
run_case("static method, typed, one call", "static", int sub () { return call1(\C::sm(), 1); },
    int sub () { return C::sm(1); });
{
    hash<string, int> h = {"a": 1};
    run_case("function, narrowed container", "function", int sub () { return call1(\fhcopy(), h) + h.size(); },
        int sub () { return fhcopy(h) + h.size(); });
    run_case("static method, narrowed container", "static",
        int sub () { return call1(\C::shcopy(), h) + h.size(); },
        int sub () { return C::shcopy(h) + h.size(); });
    run_case("bound method, narrowed container", "method",
        int sub () { return call1(\o.mhcopy(), h) + h.size(); },
        int sub () { return o.mhcopy(h) + h.size(); });
}
{
    Sub s();
    run_case("function, subclass object", "function", string sub () { return call1(\fname(), s); },
        string sub () { return fname(s); });
    run_case("static method, subclass object", "static", string sub () { return call1(\C::sname(), s); },
        string sub () { return C::sname(s); });
    run_case("bound method, subclass object", "method", string sub () { return call1(\o.mname(), s); },
        string sub () { return o.mname(s); });
}
run_case("function, softint", "function", int sub () { return call1(\fsoft(), "5"); },
    int sub () { return fsoft("5"); });
run_case("static method, softint", "static", int sub () { return call1(\C::ssoft(), "5"); },
    int sub () { return C::ssoft("5"); });
run_case("bound method, softint", "method", int sub () { return call1(\o.msoft(), "5"); },
    int sub () { return o.msoft("5"); });
run_case("function, softlist", "function", int sub () { return call1(\fsoftlist(), 1); },
    int sub () { return fsoftlist(1); });
run_case("static method, softlist", "static", int sub () { return call1(\C::ssoftlist(), 1); },
    int sub () { return C::ssoftlist(1); });
run_case("bound method, softlist", "method", int sub () { return call1(\o.msoftlist(), 1); },
    int sub () { return o.msoftlist(1); });
run_case("function, *int given NOTHING", "function", string sub () { return call1(\fopt(), NOTHING); },
    string sub () { return fopt(NOTHING); });
run_case("static method, *int given NOTHING", "static", string sub () { return call1(\C::sopt(), NOTHING); },
    string sub () { return C::sopt(NOTHING); });
run_case("bound method, *int given NOTHING", "method", string sub () { return call1(\o.mopt(), NOTHING); },
    string sub () { return o.mopt(NOTHING); });
run_case("function, auto given NOTHING", "function", string sub () { return call1(\fauto(), NOTHING); },
    string sub () { return fauto(NOTHING); });
run_case("static method, auto given NOTHING", "static", string sub () { return call1(\C::sauto(), NOTHING); },
    string sub () { return C::sauto(NOTHING); });
run_case("bound method, auto given NOTHING", "method", string sub () { return call1(\o.mauto(), NOTHING); },
    string sub () { return o.mauto(NOTHING); });
run_case("function, reference parameter", "function",
    int sub () { int v = 1; call_ref1(\fref(), \v); return v; },
    int sub () { int v = 1; fref(\v); return v; });
run_case("static method, reference parameter", "static",
    int sub () { int v = 1; call_ref1(\C::sref(), \v); return v; },
    int sub () { int v = 1; C::sref(\v); return v; });
run_case("bound method, reference parameter", "method",
    int sub () { int v = 1; call_ref1(\o.mref(), \v); return v; },
    int sub () { int v = 1; o.mref(\v); return v; });

# variants that need the generic call path
run_case("static method, synchronized", "static", int sub () { return loop(\C::ssync()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::ssync(i); } return t; });
run_case("bound method, synchronized", "method", int sub () { return loop(\o.msync()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += o.msync(i); } return t; });
run_case("static method, default argument", "static", int sub () { return loop(\C::sdef()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::sdef(i); } return t; });
run_case("bound method, default argument", "method", int sub () { return loop(\o.mdef()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += o.mdef(i); } return t; });
run_case("static method, generic class", "static", int sub () { return loop(\GI::gs()); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += G<int>::gs(i); } return t; });
{
    G<int> g();
    run_case("bound method, generic class", "method", int sub () { return loop(\g.gm()); },
        int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += g.gm(i); } return t; });
}

# the class of another Program, whose references are called by this one
const OtherSource = "%modern
class PC {
    static int add(int x) { return x + 1; }
    int madd(int x) { return x + 1; }
}
code sub mk_static() { return \\PC::add(); }
our *PC pco;
code sub mk_bound() { if (!pco) { pco = new PC(); } return \\pco.madd(); }
int sub run_static(int n) { int t = 0; for (int i = 0; i < n; ++i) { t += PC::add(i); } return t; }
int sub run_bound(int n) { PC pco(); int t = 0; for (int i = 0; i < n; ++i) { t += pco.madd(i); } return t; }
int sub loop_ref(code r, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
";
{
    Program other(PO_NEW_STYLE);
    other.parse(OtherSource, "other");
    run_case("static method, class of another Program", "static",
        int sub () { return loop(other.callFunction("mk_static")); },
        int sub () { return other.callFunction("run_static", N); });
    run_case("bound method, class of another Program", "method",
        int sub () { return loop(other.callFunction("mk_bound")); },
        int sub () { return other.callFunction("run_bound", N); });
}

# the parse options of the Program change after the calling code and the method were parsed
{
    Program other(PO_NEW_STYLE);
    other.parse(OtherSource, "other");
    other.setParseOptions(PO_ALLOW_STATEMENT_NO_EFFECT);
    run_case("static method, parse options of the Program changed", "static",
        int sub () { return other.callFunction("loop_ref", other.callFunction("mk_static"), N); },
        int sub () { return other.callFunction("run_static", N); });
    run_case("bound method, parse options of the Program changed", "method",
        int sub () { return other.callFunction("loop_ref", other.callFunction("mk_bound"), N); },
        int sub () { return other.callFunction("run_bound", N); });
}

# the body of the method was parsed with other parse options than the code that calls it
{
    Program other(PO_NEW_STYLE);
    other.parsePending(OtherSource, "other");
    other.setParseOptions(PO_ALLOW_STATEMENT_NO_EFFECT);
    other.parsePending("%modern
int sub later_loop_ref(code r, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
", "later");
    other.parseCommit();
    run_case("static method, body parse options differ", "static",
        int sub () { return other.callFunction("later_loop_ref", other.callFunction("mk_static"), N); },
        int sub () { return other.callFunction("run_static", N); });
    run_case("bound method, body parse options differ", "method",
        int sub () { return other.callFunction("later_loop_ref", other.callFunction("mk_bound"), N); },
        int sub () { return other.callFunction("run_bound", N); });
}

# the object of the reference has been deleted: the generic call's exception
{
    C d();
    code r = \d.m();
    C alias = d;
    delete d;
    # the error of the call: its description names the method as the call through the reference or the direct call
    # does
    run_case("bound method, deleted object", "method", string sub () { return call_err(r, 1); },
        string sub () { try { alias.m(1); return "no exception"; } catch (hash<ExceptionInfo> ex) { return ex.err; } });
}

# a method that releases the last strong reference to its object, which the call keeps until it returns: its
# destructor does not run while the method runs
our *Releaser releaser_holder;
our bool releaser_destroyed;

class Releaser {
    destructor() {
        releaser_destroyed = True;
    }

    # does not use self after the release
    int run(int x) {
        releaser_holder = NOTHING;
        return releaser_destroyed ? -1000000 : x;
    }

    static int direct(int x) {
        releaser_destroyed = False;
        releaser_holder = new Releaser();
        return releaser_holder.run(x);
    }

    static int byRef(int x) {
        releaser_destroyed = False;
        releaser_holder = new Releaser();
        code r = \releaser_holder.run();
        return r(x);
    }
}

run_case("bound method, method releases its object", "method",
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += Releaser::byRef(i); } return t; },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += Releaser::direct(i); } return t; });

# a reference to a private method made in its class, called from outside the class
run_case("bound method, private method called from outside", "method",
    int sub () { return loop(C::mkPrivRef(o)); },
    int sub () { int t = 0; for (int i = 0; i < N; ++i) { t += C::callPm(o, i); } return t; });

# the Program has a thread entry handler: a thread that calls the references runs it once
const HandlerSource = "%modern
class PC {
    static int add(int x) { return x + 1; }
    int madd(int x) { return x + 1; }
}
int sub loop_ref(code r, int n) { int t = 0; for (int i = 0; i < n; ++i) { t += r(i); } return t; }
int sub run_static(int n) {
    Qore::Thread::Queue q();
    background sub () { q.push(loop_ref(\\PC::add(), n)); }();
    return q.get();
}
int sub run_bound(int n) {
    PC p();
    Qore::Thread::Queue q();
    background sub () { q.push(loop_ref(\\p.madd(), n)); }();
    return q.get();
}
int sub direct_static(int n) {
    Qore::Thread::Queue q();
    background sub () { int t = 0; for (int i = 0; i < n; ++i) { t += PC::add(i); } q.push(t); }();
    return q.get();
}
int sub direct_bound(int n) {
    PC p();
    Qore::Thread::Queue q();
    background sub () { int t = 0; for (int i = 0; i < n; ++i) { t += p.madd(i); } q.push(t); }();
    return q.get();
}
";
string sub with_handler(string func) {
    Program p(PO_NEW_STYLE);
    p.parse(HandlerSource, "handler");
    Queue log();
    p.setThreadEntryHandler(sub () { log.push(1); });
    int t = p.callFunction(func, N);
    return sprintf("%d handled %d", t, log.size());
}
run_case("static method, thread entry handler", "static", string sub () { return with_handler("run_static"); },
    string sub () { return with_handler("direct_static"); });
run_case("bound method, thread entry handler", "method", string sub () { return with_handler("run_bound"); },
    string sub () { return with_handler("direct_bound"); });

# a Program calls a module's function through references that it made: without a sandbox, the calls take the fast
# path; a sandboxed Program's calls take the generic call path
const ModuleCallerSource = "%modern
int sub run_typed(int n) {
    code r = \\CallRefAdmissionProgramModule::f();
    int t = 0;
    for (int i = 0; i < n; ++i) { t += r(i); }
    return t;
}
int sub run_untyped(int n) {
    code r = \\CallRefAdmissionProgramModule::fu();
    int t = 0;
    for (int i = 0; i < n; ++i) { t += r(i); }
    return t;
}
int sub direct(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) { t += CallRefAdmissionProgramModule::fu(i); }
    return t;
}
";
foreach bool sandboxed in ((False, True)) {
    # a module of its own: the one that this program requires is compiled into its executable (qcc), which cannot load
    # it a second time
    Program mp(PO_NEW_STYLE | PO_NO_INHERIT_USER_FUNC_VARIANTS);
    if (sandboxed) {
        mp.setSandboxManager(new SandboxManager());
    }
    mp.loadModule(get_script_dir() + "/CallRefAdmissionProgramModule.qm");
    mp.parse(ModuleCallerSource, sandboxed ? "sandboxed" : "caller");
    string who = sandboxed ? "sandboxed caller" : "other Program";
    run_case(who + ", module function, typed", "function",
        int sub () { return mp.callFunction("run_typed", N); }, int sub () { return mp.callFunction("direct", N); });
    run_case(who + ", module function, untyped", "function",
        int sub () { return mp.callFunction("run_untyped", N); }, int sub () { return mp.callFunction("direct", N); });
}
