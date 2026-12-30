%modern
# the release order of the temporary arguments that a call gives to a callee whose parameter takes them over, in and
# outside try blocks (issue #6105); the AST interpreter's output is fast-entry-take-over.expected

class T {
    private { string n; }
    constructor(string n) { self.n = n; }
    destructor() { printf("dtor %s\n", n); }
}

sub log(string s) { printf("%s\n", s); }

# the parameter is written: the temporary is destroyed at the write
int sub w(list<auto> l) { int n = l.size(); l = (); log("w written"); return n; }
# the parameter is written, then an exception is raised
int sub wx(list<auto> l) { l = (); log("wx written"); throw "WX"; }
# an exception is raised before the parameter is written
int sub xw(list<auto> l, bool t) { if (t) { throw "XW"; } l = (); return 0; }
# two parameters: the first is written, the second only read
int sub w2(list<auto> a, list<auto> b) { a = (); log("w2 written a"); return b.size(); }
# two parameters: the second is written
int sub w2b(list<auto> a, list<auto> b) { b = (); log("w2b written b"); return a.size(); }
# the value is kept in a local before the parameter is written
list<auto> sub keep(list<auto> l) { list<auto> r = l; l = (); log("keep written"); return r; }
# recursion
int sub rec(list<auto> l, int d) { if (d) { rec((0, new T("rec" + d)), d - 1); } l = (); log("rec written " + d); return d; }
# a parameter that the body does not use, beside one that it writes
int sub u(list<auto> a, list<auto> b) { a = (); log("u written"); return 0; }
# an `any` parameter that the body does not use (its argument's complex type is stripped), beside one that it writes
int sub an(any a, list<auto> b) { b = (); log("an written"); return 0; }
# a parameter that escapes into a global, beside one that is written
our list<auto> kept_global;
int sub esc(list<auto> a, list<auto> b) { a = (); kept_global = b; log("esc written"); return 0; }
# an optional parameter written with NOTHING
int sub on(*list<auto> a) { a = NOTHING; log("on written"); return 0; }
# a hash parameter and a list parameter, both written
int sub ha(hash<auto> h, list<auto> b) { b = (); h = {}; log("ha written"); return 0; }
# a parameter written by a closure
int sub cl(list<auto> a) { code c = sub () { a = (); }; c(); log("cl written"); return 0; }
# two parameters written
int sub dbl(list<auto> a, list<auto> b) { a = (); b = (); log("dbl written"); return 0; }

# the calls of the functions above, in a try block and outside
sub unused_params() {
    try {
        u((0, new T("u.a")), (0, new T("u.b")));
        log("after u");
        an((0, new T("an.a")), (0, new T("an.b")));
        log("after an");
        an({"a": new T("an.h")}, (0, new T("an.b2")));
        log("after an hash");
        esc((0, new T("esc.a")), (0, new T("esc.b")));
        log("after esc");
        remove kept_global;
        log("removed esc");
        on((0, new T("on")));
        log("after on");
        ha({"a": new T("ha.h")}, (0, new T("ha.b")));
        log("after ha");
        cl((0, new T("cl")));
        log("after cl");
        dbl((0, new T("dbl.a")), (0, new T("dbl.b")));
        log("after dbl");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    u((0, new T("ou.a")), (0, new T("ou.b")));
    log("after ou");
    an((0, new T("oan.a")), (0, new T("oan.b")));
    log("after oan");
}

# a typed list parameter
int sub wl(list<T> l) { l = (); log("wl written"); return 0; }
# a parameter with a type that a run-time check binds
int sub wt(list<auto> l, int i) { l = (); log("wt written"); return i; }

# the static methods of a final class have fast entries
final class F {
    static int s(list<auto> l) { int n = l.size(); l = (); log("F::s written"); return n; }
    static int sx(list<auto> l) { l = (); log("F::sx written"); throw "FSX"; }
}

# both method families of a class that can be subclassed
class C {
    static int s(list<auto> l) { int n = l.size(); l = (); log("s written"); return n; }
    static int sx(list<auto> l) { l = (); log("sx written"); throw "SX"; }
    int m(list<auto> l) { int n = l.size(); l = (); log("m written"); return n; }
}

class Owner {
    private { string tag; }
    constructor(string tag) { self.tag = tag; }

    string consume(list<auto> values, bool fail) {
        values = ();
        if (fail) {
            throw "OWNER-ERROR", tag;
        }
        return tag;
    }
}

final class FinalOwner {
    private { string tag = "final"; }

    string consume(list<auto> values) {
        values = ();
        return tag;
    }
}

class OtherOwner inherits Owner {
    constructor() : Owner("other") {}
    string consume(list<auto> values, bool fail) {
        values = ();
        return "override";
    }
}

class Invoker {
    private { string tag = "invoker"; }

    call(Owner target, bool fail) {
        try {
            string result = target.consume((0, new T("method")), fail);
            printf("%s returned to %s\n", result, tag);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s caught by %s\n", ex.desc, tag);
        }
    }
}

sub in_try() {
    try {
        w((0, new T("w")));
        log("after w");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        wx((0, new T("wx")));
        log("after wx");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        xw((0, new T("xw")), True);
        log("after xw");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    list<auto> kept = (0, new T("kept"));
    try {
        w2((0, new T("w2")), kept);
        log("after w2");
        w2b(kept, (0, new T("w2b")));
        log("after w2b");
        w2((0, new T("w2-a")), (0, new T("w2-b")));
        log("after w2 both");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        list<auto> r = keep((0, new T("keep")));
        log("after keep");
        remove r;
        log("removed keep");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        wl((new T("wl"),));
        log("after wl");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        rec((0, new T("rec")), 2);
        log("after rec");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        # the argument is converted when the parameter is bound, which raises an exception for the second call
        auto v = 1;
        wt((0, new T("wt")), v);
        log("after wt");
        v = "x";
        wt((0, new T("wt-bind")), v);
        log("after wt-bind");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        C::s((0, new T("s")));
        log("after s");
        C::sx((0, new T("sx")));
        log("after sx");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        F::s((0, new T("fs")));
        log("after F::s");
        F::sx((0, new T("fsx")));
        log("after F::sx");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        C c();
        c.m((0, new T("m")));
        log("after m");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        for (int i = 0; i < 2; ++i) {
            w((0, new T("loop" + i)));
            log("after loop " + i);
        }
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    log("kept " + kept.size());
}

sub outside_try() {
    w((0, new T("ow")));
    log("after ow");
    C::s((0, new T("os")));
    log("after os");
    F::s((0, new T("ofs")));
    log("after ofs");
    list<auto> kept = (0, new T("okept"));
    w2((0, new T("ow2")), kept);
    log("after ow2");
}

in_try();
log("in try done");
unused_params();
log("unused params done");
outside_try();
log("outside try done");
try {
    w((0, new T("top")));
    log("after top");
} catch (hash<ExceptionInfo> ex) {
    log("catch " + ex.err);
}

sub call_final(FinalOwner owner) {
    try {
        printf("%s returned\n", owner.consume((0, new T("final method"))));
    } catch (hash<ExceptionInfo> ex) {
        printf("unexpected: %s\n", ex.err);
    }
}

Invoker invoker();
Owner owner("owner");
invoker.call(owner, False);
invoker.call(owner, True);
invoker.call(new OtherOwner(), False);
call_final(new FinalOwner());

# an owning static method that reads its own implicit arguments (argv) when its caller has some of its own
class A {
    static int sa(list<auto> l, int i) { l = (); return i + argv.size(); }
}

sub argv_caller(int i) {
    try {
        printf("sa returned %d with %d caller arguments\n", A::sa((0, new T("sa")), i), argv.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("unexpected: %s\n", ex.err);
    }
}

argv_caller(1, 2, 3);

# calls that hand their temporaries over to the fast entry of the callee.  The type of a call's or a list's result is
# not proven when the code is compiled, so such a temporary reaches a fast entry only for a parameter without a declared
# type; the constant list has a proven type and is given to the parameter that the callee writes
const list<auto> KL = (1, "x");

int sub hw(any a, list<auto> l) { l = (); log("hw written"); return 1; }
int sub hwx(any a, list<auto> l) { l = (); log("hwx written"); throw "HWX"; }
int sub hxw(any a, list<auto> l, bool t) { if (t) { throw "HXW"; } l = (); return 0; }
# two temporaries, one of which the callee reads
int sub h2(any a, auto b, list<auto> l) { l = (); log("h2 written"); return b.size(); }
# the callee reads the temporary, before or behind the parameter that it writes
int sub hr(auto a, list<auto> l) { l = (); log("hr written"); return a.size(); }
int sub hrl(list<auto> l, auto b) { l = (); log("hrl written"); return b.size(); }
# only the written parameter takes its argument over: the call releases the one that the callee does not use
int sub hu(auto a, list<auto> l) { l = (); log("hu written"); return 1; }
# the callee keeps the value
our auto kept_auto;
int sub hk(auto a, list<auto> l) { l = (); kept_auto = a; log("hk kept"); return 1; }
int sub hrec(any a, list<auto> l, int d) {
    int next = d - 1;
    if (d) { hrec((0, new T("hrec" + d)), KL, next); }
    l = ();
    log("hrec written " + d);
    return d;
}

final class HF {
    static int s(any a, list<auto> l) { l = (); log("HF::s written"); return 1; }
    static int sx(any a, list<auto> l) { l = (); log("HF::sx written"); throw "HFSX"; }
}

class HC {
    static int s(any a, list<auto> l) { l = (); log("HC::s written"); return 1; }
    int m(any a, list<auto> l) { l = (); log("HC::m written"); return 2; }
}

class HOwner {
    private { string tag; }
    constructor(string tag) { self.tag = tag; }

    string consume(any a, list<auto> values, bool fail) {
        values = ();
        if (fail) {
            throw "HOWNER-ERROR", tag;
        }
        return tag;
    }
}

final class HFinalOwner {
    private { string tag = "hfinal"; }

    string consume(any a, list<auto> values) {
        values = ();
        return tag;
    }
}

class HOtherOwner inherits HOwner {
    constructor() : HOwner("hother") {}
    string consume(any a, list<auto> values, bool fail) {
        values = ();
        return "hoverride";
    }
}

class HInvoker {
    private { string tag = "hinvoker"; }

    call(HOwner target, bool fail) {
        try {
            string result = target.consume((0, new T("hmethod")), KL, fail);
            printf("%s returned to %s\n", result, tag);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s caught by %s\n", ex.desc, tag);
        }
    }
}

sub hand_over_in_try() {
    try {
        hw((0, new T("hw")), KL);
        log("after hw");
        hw(new T("hw.object"), KL);
        log("after hw object");
        hw({"a": new T("hw.hash")}, KL);
        log("after hw hash");
        h2((0, new T("h2.a")), (0, new T("h2.b")), KL);
        log("after h2");
        hr((0, new T("hr")), KL);
        log("after hr");
        hrl(KL, (0, new T("hrl")));
        log("after hrl");
        hu((0, new T("hu")), KL);
        log("after hu");
        hk((0, new T("hk")), KL);
        log("after hk");
        remove kept_auto;
        log("removed hk");
        int depth = 2;
        hrec((0, new T("hrec")), KL, depth);
        log("after hrec");
        HF::s((0, new T("hfs")), KL);
        log("after HF::s");
        HC::s((0, new T("hcs")), KL);
        log("after HC::s");
        HC c();
        c.m((0, new T("hcm")), KL);
        log("after HC::m");
        for (int i = 0; i < 2; ++i) {
            hw((0, new T("hloop" + i)), KL);
            log("after hloop " + i);
        }
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        hwx((0, new T("hwx")), KL);
        log("after hwx");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        hxw((0, new T("hxw")), KL, True);
        log("after hxw");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
    try {
        HF::sx((0, new T("hfsx")), KL);
        log("after HF::sx");
    } catch (hash<ExceptionInfo> ex) {
        log("catch " + ex.err);
    }
}

sub hand_over_outside_try(HFinalOwner owner) {
    hw((0, new T("ohw")), KL);
    log("after ohw");
    h2((0, new T("oh2.a")), (0, new T("oh2.b")), KL);
    log("after oh2");
    hr((0, new T("ohr")), KL);
    log("after ohr");
    HF::s((0, new T("ohfs")), KL);
    log("after ohfs");
    printf("%s returned\n", owner.consume((0, new T("hfinal method")), KL));
}

hand_over_in_try();
log("hand over in try done");
hand_over_outside_try(new HFinalOwner());
log("hand over outside try done");
HInvoker hinvoker();
HOwner howner("howner");
hinvoker.call(howner, False);
hinvoker.call(howner, True);
hinvoker.call(new HOtherOwner(), False);
