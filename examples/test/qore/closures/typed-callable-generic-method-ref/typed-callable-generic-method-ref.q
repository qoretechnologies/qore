# Copyright 2026 Qore Technologies, s.r.o.
# qore#10210: a call reference to a method of an object of a generic class substitutes the object's type arguments,
# and inherited variants of an object method reference are checked as well.
%modern

class Box<T> {
    public {
        T v;
        *code<T()> self_cb;
    }
    constructor(T x) {
        v = x;
        self_cb = \val();
    }
    T val() { return v; }
    Box<T> me() { return self; }
    T echo(T x, int extra = 0) { return x; }
    list<T> asList() { return (v,); }
    hash<string, T> asHash() { return {"k": v}; }
    code<T()> asCode() { return \val(); }
    Box<T> localMeRef() {
        code<Box<T>()> c = \me();
        return c();
    }
    U id<U>(U x) { return x; }
    static T makeVal(T x) { return x; }
}

class IntBox inherits Box<int> {
    constructor(int x) : Box(x) {}
    code subValRef() { return \val(); }
}

class Pair<K, V> {
    public { K k; V v; }
    constructor(K key, V val) { k = key; v = val; }
    K getKey() { return k; }
    V getVal() { return v; }
}

class Plain {
    int getInt() { return 5; }
}

class GrandParent {
    string m(string s) { return "g:" + s; }
    code baseRef() { return \m(); }
}

class Parent inherits GrandParent {
    int m(int n) { return n + 1; }
}

class Child inherits Parent {}

# parent with private:internal variant, child with public variant of same name
class InternalBase {
    private:internal string m(string s) { return "secret:" + s; }
}

class PublicChild inherits InternalBase {
    public int m(int n) { return n * 2; }
}

# generic class inheriting from a generic parent
class ChildPair<K, V> inherits Box<V> {
    public { K k; }
    constructor(K key, V val) : Box(val) { k = key; }
    K getKey() { return k; }
}

# overriding method (value type of reference is plain call reference; assignments still checked)
class BaseOver {
    int f() { return 1; }
}

class ChildOver inherits BaseOver {
    int f() { return 2; }
}

class Holder {
    public {
        *code<int()> fn;
    }
}

Box<int> i(42);
Box<string> s("w");
IntBox ib(7);
auto aib = new IntBox(9);

# int and string: accepted
code<int()> fi = \i.val();
code<string()> fs = \s.val();
printf("int=%d str=%s self_cb=%d\n", fi(), fs(), i.self_cb());

# int and string: refused
try {
    code<int()> bad = \s.val();
    printf("accepted bad int: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad int: %s\n", ex.err);
}
try {
    code<string()> bad = \i.val();
    printf("accepted bad str: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad str: %s\n", ex.err);
}

# the class itself (Box<T> me()) and local code<Box<T>()> = \me() inside generic class
code<Box<int>()> mi = \i.me();
code<Box<string>()> ms = \s.me();
printf("me=%d,%s local=%d\n", mi().v, ms().v, i.localMeRef().v);
try {
    code<Box<string>()> bad = \i.me();
    printf("accepted bad me: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad me: %s\n", ex.err);
}

# subclass binding T (typed, dynamic/untyped, and internal \val() MethodCallReferenceNode)
code<int()> sib = \ib.val();
code<Box<int>()> mib = \ib.me();
code<int()> saib = \aib.val();
code<int()> mref = ib.subValRef();
printf("sub=%d,%d,%d,%d\n", sib(), mib().v, saib(), mref());
try {
    code<string()> bad = \ib.val();
    printf("accepted bad sub: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad sub: %s\n", ex.err);
}
try {
    code<string()> bad = \aib.val();
    printf("accepted bad dyn sub: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad dyn sub: %s\n", ex.err);
}
try {
    code<string()> bad = ib.subValRef();
    printf("accepted bad mref: %y\n", bad());
} catch (hash<ExceptionInfo> ex) {
    printf("bad mref: %s\n", ex.err);
}

# typed member: accepted and refused
Holder h();
h.fn = \i.val();
printf("member=%d\n", h.fn());
try {
    h.fn = \s.val();
    printf("accepted bad member: %y\n", h.fn());
} catch (hash<ExceptionInfo> ex) {
    printf("bad member: %s\n", ex.err);
}

# list<code<...>>: accepted and refused
list<code<int()>> lst = (\i.val(), \ib.val());
printf("list=%d,%d\n", lst[0](), lst[1]());
try {
    list<code<int()>> bad = (\s.val(),);
    printf("accepted bad list: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad list: %s\n", ex.err);
}

# default arg + parameter contravariance + required bound T
code<int(int)> ei = \i.echo();
printf("echo=%d\n", ei(11));
try {
    code<int(string)> bad = \i.echo();
    printf("accepted bad param: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad param: %s\n", ex.err);
}
try {
    code<int()> bad = \i.echo();
    printf("accepted missing param: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("missing param: %s\n", ex.err);
}

# inherited variants (GrandParent -> Parent -> Child): \c.m(), \p.m(), \m() in base class
Parent p();
Child c();
code<string(string)> ps = \p.m();
code<int(int)> pi = \p.m();
code<string(string)> cs = \c.m();
code<int(int)> ci = \c.m();
code<string(string)> bs = c.baseRef();
code<int(int)> bi = c.baseRef();
printf("inh=%s,%d,%s,%d,%s,%d\n", ps("a"), pi(1), cs("b"), ci(2), bs("c"), bi(3));
try {
    code<bool(bool)> bad = \c.m();
    printf("accepted bad inh: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad inh: %s\n", ex.err);
}

# ordinary non-generic class (also via untyped auto -> RunTimeObjectMethodReferenceNode)
auto ap = new Plain();
code<int()> plain_ok = \ap.getInt();
printf("plain=%d\n", plain_ok());
try {
    code<string()> bad = \ap.getInt();
    printf("accepted bad plain: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad plain: %s\n", ex.err);
}

# two type parameters (Pair<string, int>)
Pair<string, int> pr("k", 99);
code<string()> pk = \pr.getKey();
code<int()> pv = \pr.getVal();
printf("pair=%s,%d\n", pk(), pv());
try {
    code<int()> bad = \pr.getKey();
    printf("accepted bad pair: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad pair: %s\n", ex.err);
}

# T inside list<T>, hash<string, T>, and code<T()>
code<list<int>()> gl = \i.asList();
code<hash<string, int>()> gh = \i.asHash();
code<code<int()>()> gc = \i.asCode();
printf("nested=%d,%d,%d\n", gl()[0], gh().k, gc()());
try {
    code<list<string>()> bad = \i.asList();
    printf("accepted bad listT: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad listT: %s\n", ex.err);
}
try {
    code<hash<string, string>()> bad = \i.asHash();
    printf("accepted bad hashT: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad hashT: %s\n", ex.err);
}
try {
    code<code<string()>()> bad = \i.asCode();
    printf("accepted bad codeT: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad codeT: %s\n", ex.err);
}

# static method on subclass binding T
code<int(int)> sm = \IntBox::makeVal();
printf("static=%d\n", sm(13));
try {
    code<string(string)> bad = \IntBox::makeVal();
    printf("accepted bad static: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad static: %s\n", ex.err);
}

# method with its own unbound type parameter U
code<auto(auto)> idref = \i.id();
printf("method_tp=%d\n", idref(17));

# value-erased generic object (Box<auto>): auto return accepted, Box<int> return refused
Box<auto> raw(21);
code<auto()> rawref = \raw.val();
printf("raw=%d\n", rawref());
try {
    code<Box<int>()> bad = \raw.me();
    printf("accepted bad raw: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad raw: %s\n", ex.err);
}

# deleted object still preserves instantiated type for signature check
Box<int> doomed(5);
code dref = \doomed.val();
delete doomed;
code<int()> dok = dref;
printf("deleted_ok=%y\n", dok.type());
try {
    code<string()> bad = dref;
    printf("accepted bad deleted: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad deleted: %s\n", ex.err);
}

# private:internal parent variant must not be accepted via child reference
PublicChild pc();
code<int(int)> pc_ok = \pc.m();
printf("internal_ok=%d\n", pc_ok(6));
try {
    code<string(string)> bad = \pc.m();
    printf("accepted bad internal: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad internal: %s\n", ex.err);
}

# generic class with generic parent (ChildPair<string, int> inherits Box<int>)
ChildPair<string, int> cp("a", 33);
code<int()> cpv = \cp.val();
code<Box<int>()> cpm = \cp.me();
printf("gen_parent=%d,%d\n", cpv(), cpm().v);
try {
    code<string()> bad = \cp.val();
    printf("accepted bad gen_parent: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad gen_parent: %s\n", ex.err);
}

# overriding method: value type is plain call reference, assignments still checked
ChildOver co();
auto oref = \co.f();
code<int()> o_ok = oref;
printf("over_type=%s over_val=%d\n", oref.fullType(), o_ok());
try {
    code<string()> bad = oref;
    printf("accepted bad over: %y\n", bad);
} catch (hash<ExceptionInfo> ex) {
    printf("bad over: %s\n", ex.err);
}

# an optional parameter that a call does not give has no part in the choice of the variant, in both orders of
# declaration; the longer variant is the one of the other type
int sub opt1(int n) { return n + 1; }
string sub opt1(int n, *string s) { return "long"; }
string sub opt2(int n, *string s) { return "long"; }
int sub opt2(int n) { return n + 2; }

class Opt {
    int m1(int n) { return n + 3; }
    string m1(int n, *string s) { return "long"; }
    string m2(int n, *string s) { return "long"; }
    int m2(int n) { return n + 4; }
}

Opt opt();
code<int(int)> o1 = \opt1();
code<int(int)> o2 = \opt2();
code<int(int)> o3 = \opt.m1();
code<int(int)> o4 = \opt.m2();
printf("optional=%d,%d,%d,%d\n", o1(10), o2(10), o3(10), o4(10));
