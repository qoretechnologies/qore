#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# the script of refused-types.qtest: values are used with types that are beyond a limit

%modern

hashdecl H<T> { *T v; }

# a class whose type is within the limits when the type of its parent class is not
class Parent<T> {
    public { *T v; }
    int set(*T x) { v = x; return 1; }
}
class Child<T> inherits Parent<C<C<C<T>>>> {
}

# holds a value of any type
class Holder inherits Serializable {
    public { auto v; }
    constructor(auto x) { v = x; }
}

class Pair<T, U> {
    auto emptyList() { list<Pair<T, U>> y = (); return y; }
}

class Saved<T> inherits Serializable {
    public { *int i; }
    auto testType(auto x) { return x instanceof C<C<C<T>>>; }
}

auto sub noValue() {
}

int sub took<T>(*T v) {
    return 1;
}

# a member without a value, of a type that is refused when that of an object C<T> is just within the limits
class Unset<T> {
    private { *list<C<C<C<T>>>> none; }
    auto get() { *list<C<C<C<T>>>> y = self.none; return y.typeCode(); }
}

# here C<C<T>> is one level above the limit: it is not refused, and a list of it accepts what its text says, also no
# value
class UnsetAbove<T> {
    private { *list<C<C<T>>> none; }
    auto get() { *list<C<C<T>>> y = self.none; return y.typeCode(); }
}

class C<T> {
    public { *T v; }

    # the next object has a type with one more level
    auto next() { return new C<C<T>>(); }

    auto testInstanceof(auto x) { return x instanceof C<C<C<T>>>; }
    auto testInstanceofHandled(auto x) {
        try {
            return x instanceof C<C<C<T>>>;
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
    auto testInstanceofList(auto x) { return x instanceof list<C<C<C<T>>>>; }
    auto testCast(auto x) { return cast<*C<C<C<T>>>>(x).className(); }
    auto testCastClass(auto x) { return cast<C<C<C<T>>>>(x).className(); }
    # a cast of the literal NOTHING is NOTHING when the code is parsed and needs no type at run time
    auto testCastNothing(auto x) { return cast<*C<C<C<T>>>>(noValue()); }
    auto testCastDefault(auto x) { return castDefault(); }
    auto testCastList(auto x) { return cast<list<C<C<C<T>>>>>((x,)).size(); }
    auto testCastHash(auto x) { return cast<hash<string, C<C<C<T>>>>>({"a": x}).size(); }
    auto testParam(auto x) { return param(x); }
    auto testReturn(auto x) { return ret(x).className(); }
    auto testLocal(auto x) { *C<C<C<T>>> y = x; return y.className(); }
    auto testSoftList(auto x) { *softlist<C<C<C<T>>>> y = x; return y.size(); }
    auto testHash(auto x) { hash<string, C<C<C<T>>>> y = {"a": x}; return y.size(); }
    auto testNewList(auto x) { list<C<C<C<T>>>> y(); y += x; return y.size(); }
    auto testListLevels(auto x) { list<list<C<C<C<T>>>>> y = ((x,),); return y.size(); }
    auto testNewHashDecl(auto x) { hash<H<C<C<C<T>>>>> y(); return y.size(); }
    auto testBuiltin(auto x) { Queue<C<C<C<T>>>> y(); y.push(x); return y.size(); }
    auto testParent(auto x) { Child<T> y(); return y.set(x); }
    auto testVariant(auto x) { return choose(x); }
    auto testUnion(auto x) { *union<int, C<C<C<T>>>> y = x; return y.typeCode(); }
    auto testCode(auto x) { *code<C<C<C<T>>>()> y = auto sub () { return x; }; return y.typeCode(); }
    auto testExtends(auto x) { return x instanceof C<? extends C<C<C<T>>>>; }
    auto testSuper(auto x) { return x instanceof C<? super C<C<C<T>>>>; }
    auto testEmptyMap(auto x) { list<auto> e = (); return (map cast<C<C<C<T>>>>($1), e).size(); }
    auto testEmptyMapSelect(auto x) { list<auto> e = (); return (map cast<C<C<C<T>>>>($1), e, exists $1).size(); }
    auto testEmptySelect(auto x) {
        list<auto> e = ();
        return (select (map cast<C<C<C<T>>>>($1), e), exists $1).size();
    }
    auto testEmptyHashMap(auto x) { list<auto> e = (); return (map {"a": cast<C<C<C<T>>>>($1)}, e).size(); }
    auto testEmptyHashMapIterator(auto x) {
        list<auto> e = ();
        return (map {"a": cast<C<C<C<T>>>>($1)}, e.iterator()).size();
    }
    auto testEmptyHashMapSelect(auto x) {
        list<auto> e = ();
        return (map {"a": cast<C<C<C<T>>>>($1)}, e, exists $1).size();
    }
    auto testEmptyHashMapSelectIterator(auto x) {
        list<auto> e = ();
        return (map {"a": cast<C<C<C<T>>>>($1)}, e.iterator(), exists $1).size();
    }
    auto testHashMap(auto x) { list<auto> l = (x,); return (map {"a": cast<C<C<C<T>>>>($1)}, l).size(); }
    auto testHashMapIterator(auto x) {
        list<auto> l = (x,);
        return (map {"a": cast<C<C<C<T>>>>($1)}, l.iterator()).size();
    }
    auto testHashMapSelect(auto x) {
        list<auto> l = (x,);
        return (map {"a": cast<C<C<C<T>>>>($1)}, l, exists $1).size();
    }
    # no element is taken
    auto testHashMapSelectNone(auto x) {
        list<auto> l = (x,);
        return (map {"a": cast<C<C<C<T>>>>($1)}, l, !exists $1).size();
    }
    auto testPush(auto x) { *list<C<C<C<T>>>> y; push y, x; return y.size(); }
    auto testUnshift(auto x) { *list<C<C<C<T>>>> y; unshift y, x; return y.size(); }
    auto testKey(auto x) { *hash<string, C<C<C<T>>>> y; y{"a"} = x; return y.size(); }
    auto testClosure(auto x) { auto f = auto sub (*C<C<C<T>>> y) { return y.className(); }; return f(x); }

    # the type of the list is beyond a limit when that of its elements is not
    auto ownList(auto x) { list<C<T>> y = (x,); return y.size(); }
    auto emptyList() { list<C<T>> y = (); return y; }
    auto emptyHash() { hash<string, C<T>> y = {}; return y; }
    auto pair() { return new Pair<C<T>, int>(); }

    auto testUnsetMember(auto x) { return (new Unset<T>()).get(); }
    auto testUnsetMemberAbove(auto x) { return (new UnsetAbove<T>()).get(); }

    # types that are one level above the limit by their own level, when that of the object is just within it
    auto testAboveInstanceof(auto x) { return x instanceof C<C<T>>; }
    auto testAboveClass(auto x) { *C<C<T>> y = x; return y.typeCode(); }
    auto testAboveNothing(auto x) { *C<C<T>> y = noValue(); return y.typeCode(); }
    auto testAboveUnion(auto x) { *union<int, C<T>> y = x; return y.typeCode(); }
    auto testAboveUnionList(auto x) { list<union<int, C<T>>> y = (x,); return y.size(); }
    auto testAboveCode(auto x) { code<C<T>()> y = auto sub () { return self; }; return y().typeCode(); }
    auto testAboveCodeOther(auto x) { *code<C<T>()> y = x; return y.typeCode(); }

    private auto castDefault(auto y = cast<*C<C<C<T>>>>(noValue())) { return y; }

    private int param(*C<C<C<T>>> x) { return 1; }
    private *C<C<C<T>>> ret(auto x) { return x; }
    auto testReference(auto x) { code f = \took<C<C<C<T>>>>(); return f(x); }

    private string choose(C<C<C<T>>> x) { return "class"; }
    private string choose(auto x) { return "auto"; }
}

# the methods of C<T> that use the type C<C<C<T>>>, which has two levels more than their object's; a type with one level
# more than the limits allow can be made for a check, and no object has it, but a class, union or code type that is made
# of it is refused
const Methods = (
    "testInstanceof", "testInstanceofHandled", "testInstanceofList", "testCast", "testCastClass",
    "testCastNothing", "testCastDefault", "testCastList", "testCastHash", "testParam", "testReturn",
    "testLocal", "testSoftList", "testHash", "testNewList",
    "testListLevels", "testNewHashDecl", "testBuiltin", "testParent", "testVariant", "testUnion",
    "testCode", "testExtends", "testSuper", "testEmptyMap", "testEmptyMapSelect", "testEmptySelect",
    "testEmptyHashMap", "testEmptyHashMapIterator", "testEmptyHashMapSelect", "testEmptyHashMapSelectIterator",
    "testHashMap", "testHashMapIterator", "testHashMapSelect", "testHashMapSelectNone", "testPush",
    "testUnshift", "testKey", "testClosure",
    "testReference", "testUnsetMember", "testUnsetMemberAbove", "testAboveInstanceof", "testAboveClass",
    "testAboveNothing", "testAboveUnion", "testAboveUnionList", "testAboveCode", "testAboveCodeOther",
);

# ordinary types and calls with several variants; nothing here is near a limit
namespace Plain {
    string sub plainVariant(int x) { return "int"; }
    string sub plainVariant(string x) { return "string"; }
    string sub plainVariant(*list<int> x) { return "list of int"; }
    string sub plainVariant(hash<auto> x) { return "hash"; }
    string sub plainVariant(auto x) { return "auto"; }
    string sub plainVariant(int x, string y) { return "int, string"; }
    string sub plainVariant(int x, auto y) { return "int, auto"; }

    class Calls {
        public { string made; }
        constructor(int x) { made = "int"; }
        constructor(*list<int> x) { made = "list of int"; }
        constructor(auto x) { made = "auto"; }
        string meth(int x) { return "int"; }
        string meth(softint x, int y) { return "softint, int"; }
        string meth(*list<int> x) { return "list of int"; }
        string meth(auto x) { return "auto"; }
        static string stat(int x) { return "int"; }
        static string stat(*list<int> x) { return "list of int"; }
        static string stat(auto x) { return "auto"; }
    }

    class Derived inherits Calls {
        string meth(string x) { return "string"; }
    }

    class Box<T> {
        public { *T v; }
        string meth(list<T> x) { return "list of T"; }
        string meth(hash<string, T> x) { return "hash of T"; }
        static string stat(list<T> x) { return "list of T"; }
        static string stat(hash<string, T> x) { return "hash of T"; }
    }

    # a type parameter with a default that is resolved by its name in compiled code
    class Def<T, U = list<*int>> {
        public { T v; *U u; }
        constructor(T x) { v = x; }
        constructor(T x, string y) { v = x; }
        string type() { return self.fullType(); }
        static string stat(T x) { *U y = (1,); return y.fullType(); }
    }
}

const Values = (
    1, "a", 1.5, NOTHING, NULL, (), (1, 2), ("a", 1), {"a": 1}, True,
);

sub variants() {
    foreach auto v in (Values) {
        Calls c = new Calls(v);
        Derived d();
        Box<int> b();
        printf("variants %y: %s, %s, %s, %s, %s", v, plainVariant(v), c.made, c.meth(v), d.meth(v), Calls::stat(v));
        printf(", %s, %s, %s", call_function("plainVariant", v), call_object_method(c, "meth", v),
            call_static_method("Calls", "stat", v));
        printf(", %s, %s, %s, %s\n", create_object("Calls", v).made,
            given(string sub () { return b.meth(v); }),
            given(string sub () { return call_object_method(b, "meth", v); }),
            given(string sub () { return Box<int>::stat(v); }));
    }
    printf("variants of two: %s, %s, %s, %s, %s\n", plainVariant(1, "a"),
        plainVariant(1, 2), call_function("plainVariant", 1, "a"),
        (new Calls()).meth("1", 2), (new Calls()).made);
    printf("variants missing: %s\n",
        given(string sub () { return call_object_method(new Box<int>(), "meth", 1, "a", 2); }));
}

# a map of one member in generic code: over a list with an element, over an empty one, and over no value
string sub mapMember<T>(T v) {
    list<hash<H<T>>> l = (new hash<H<T>>({"v": v}),);
    list<hash<H<T>>> e = ();
    string rv = sprintf("%s %y, %s %y", (map $1.v, l).fullType(), (map $1.v, l), (map $1.v, e).fullType(),
        (map $1.v, e));
    delete l;
    return sprintf("%s, %y", rv, (map $1.v, l));
}

string sub given(code f) {
    try {
        return f();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# uses ordinary types; compiled code reads them from their names
string sub plain(string name, auto x, int refuse) {
    try {
%ifdef QoreDebug
        dbg_refuse_type_stack(refuse);
        on_exit dbg_refuse_type_stack(0);
%endif
        switch (name) {
            case "local": { list<*int> l = x; return l.fullType(); }
            case "nothing": { *list<*int> l; l = NOTHING; return sprintf("%y", l); }
            case "hash": { hash<string, list<*int>> h = {"a": x}; return h.fullType(); }
            case "softlist": { softlist<*int> l = 1; return l.fullType(); }
            case "new": { list<list<*int>> l(); l += (x,); return l.fullType(); }
            case "cast": return cast<list<*int>>(x).fullType();
            case "instanceof": return sprintf("%y %y", x instanceof list<*int>, x instanceof list<*string>);
            case "return": return plainReturn(x).fullType();
            case "param": return plainParam(x);
            case "closure": { auto f = string sub (*list<*int> y) { return y.fullType(); }; return f(x); }
            case "map": { list<auto> e = (); list<list<*int>> l = map cast<list<*int>>($1), e; return l.fullType(); }
            case "hashdecl": { hash<KeyValueInfo<list<*int>>> h({"key": "a", "value": x}); return h.value.fullType(); }
            case "class": { Box<list<*int>> b(); b.v = x; return b.v.fullType(); }
            case "class cast": return sprintf("%y", cast<*Box<list<*int>>>(NOTHING));
            case "default": return (new Def(1)).type();
            case "default static": return Def::stat(1);
        }
        return "?";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

*list<*int> sub plainReturn(auto x) { return x; }
string sub plainParam(*list<*int> x) { return x.fullType(); }

const PlainNames = (
    "local", "nothing", "hash", "softlist", "new", "cast", "instanceof", "return", "param", "closure", "map",
    "hashdecl", "class", "class cast", "default", "default static",
);

# code with a value of a type that a method or a member of a generic class gives, which the code does not take
const ParseCode = {
    "return": "return b.get();",
    "return hashdecl": "return b.decl();",
    "return list": "return b.lst();",
    "return hash": "return b.hsh();",
    "assignment": "int i = b.get(); return i;",
    "later assignment": "int i; i = b.get(); return i;",
    "argument": "return arg(b.get());",
    "member": "b.m = 1;",
    "push": "push b.m, 1;",
    "unshift": "unshift b.m, 1;",
    "splice": "splice b.m, 1;",
    "extract": "auto x = extract b.m, 1; return x;",
    "call": "auto x = b.get()(); return x;",
    "shift": "auto x = shift b.m; return x;",
    "pop": "auto x = pop b.m; return x;",
    "regex": "b.m =~ s/a/b/;",
    "transliteration": "b.m =~ tr/a/b/;",
    "index": "auto x = b.get()[0]; return x;",
    "offset": "list<int> l = (1,); return l[b.get()];",
    "minus": "auto x = -b.get(); return x;",
    "plus": "auto x = +b.get(); return x;",
    "or": "auto x = b.get() | 1; return x;",
    "or right": "auto x = 1 | b.get(); return x;",
    "xor": "auto x = b.get() ^ 1; return x;",
    "xor right": "auto x = 1 ^ b.get(); return x;",
    "and": "auto x = b.get() & 1; return x;",
    "shift left": "auto x = b.get() << 1; return x;",
    "shift left right": "auto x = 1 << b.get(); return x;",
    "shift right": "auto x = b.get() >> 1; return x;",
    "shift right right": "auto x = 1 >> b.get(); return x;",
    "instanceof": "auto x = b.get() instanceof int; return x;",
};

# the error or warning of the code, and if it names the type; the type of the expression that the code uses in place of b
# has the given number of levels: it is not written, as a written name with a generic class can have only 6
string sub parseError(string code, int levels) {
    code =~ s/\bb\./BOX./g;
    code = replace(code, "BOX", "b" + strmul(".next", levels - 1));
    Program p(PO_MODERN);
    try {
        *hash<auto> w = p.parse("hashdecl D<T> { *T v; }\n"
            "class Box<T> {\n"
            "    public { *hash<D<list<list<T>>>> m; Box<Box<T>> next; }\n"
            "    *hash<D<list<list<T>>>> get() { return NOTHING; }\n"
            "    hash<D<list<list<T>>>> decl() { return new hash<D<list<list<T>>>>(); }\n"
            "    *list<hash<D<list<list<T>>>>> lst() { return NOTHING; }\n"
            "    *hash<string, hash<D<list<list<T>>>>> hsh() { return NOTHING; }\n"
            "}\n"
            "int sub arg(int i) { return i; }\n"
            + (code =~ /^return (b\.|arg)/ ? "int" : "auto") + " sub test(Box<int> b) {\n"
            + code + "\n"
            "}\n", "test", WARN_INVALID_OPERATION);
        return w ? w.err + (w.desc =~ /D</ ? " named" : "") : "none";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /D</ ? " named" : "");
    }
}

# a value and what the call with it gives
string sub result(object o, string method, auto x) {
    try {
        return sprintf("%y", call_object_method(o, method, x));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

%ifdef QoreDebug
# hashdecls with a member whose type is made with that of the hashdecl, which is where the stack is checked; each row has
# its own of both, as a type is made once
hashdecl NewIn<T> { *T v; }
hashdecl New<T> { *hash<NewIn<list<T>>> m; *T x; }
hashdecl CastIn<T> { *T v; }
hashdecl Cast<T> { *hash<CastIn<list<T>>> m; *T x; }
hashdecl LocalIn<T> { *T v; }
hashdecl Local<T> { *hash<LocalIn<list<T>>> m; *T x; }
hashdecl NothingIn<T> { *T v; }
hashdecl Nothing<T> { *hash<NothingIn<list<T>>> m; *T x; }
hashdecl InstIn<T> { *T v; }
hashdecl Inst<T> { *hash<InstIn<list<T>>> m; *T x; }
hashdecl ListIn<T> { *T v; }
hashdecl List<T> { *hash<ListIn<list<T>>> m; *T x; }
hashdecl MemberIn<T> { *T v; }
hashdecl Member<T> { *hash<MemberIn<list<T>>> m; *T x; }
hashdecl FuncIn<T> { *T v; }
hashdecl Func<T> { *hash<FuncIn<list<T>>> m; *T x; }
hashdecl MethIn<T> { *T v; }
hashdecl Meth<T> { *hash<MethIn<list<T>>> m; *T x; }
hashdecl NameIn<T> { *T v; }
hashdecl Name<T> { *hash<NameIn<list<T>>> m; *T x; }
hashdecl StatIn<T> { *T v; }
hashdecl Stat<T> { *hash<StatIn<list<T>>> m; *T x; }
hashdecl StatNameIn<T> { *T v; }
hashdecl StatName<T> { *hash<StatNameIn<list<T>>> m; *T x; }
hashdecl StatArgsIn<T> { *T v; }
hashdecl StatArgs<T> { *hash<StatArgsIn<list<T>>> m; *T x; }
hashdecl CtorIn<T> { *T v; }
hashdecl Ctor<T> { *hash<CtorIn<list<T>>> m; *T x; }
hashdecl MapIn<T> { *T v; }
hashdecl Map<T> { *hash<MapIn<list<T>>> m; *T x; }
hashdecl HashMapIn<T> { *T v; }
hashdecl HashMap<T> { *hash<HashMapIn<list<T>>> m; *T x; }
hashdecl HashMapIteratorIn<T> { *T v; }
hashdecl HashMapIterator<T> { *hash<HashMapIteratorIn<list<T>>> m; *T x; }
hashdecl HashMapListIn<T> { *T v; }
hashdecl HashMapList<T> { *hash<HashMapListIn<list<T>>> m; *T x; }
hashdecl HashMapSelectIn<T> { *T v; }
hashdecl HashMapSelect<T> { *hash<HashMapSelectIn<list<T>>> m; *T x; }
hashdecl HashMapSelectIteratorIn<T> { *T v; }
hashdecl HashMapSelectIterator<T> { *hash<HashMapSelectIteratorIn<list<T>>> m; *T x; }
hashdecl HashMapSelectListIn<T> { *T v; }
hashdecl HashMapSelectList<T> { *hash<HashMapSelectListIn<list<T>>> m; *T x; }
hashdecl RefIn<T> { *T v; }
hashdecl Ref<T> { *hash<RefIn<list<T>>> m; *T x; }
hashdecl LvalIn<T> { *T v; }
hashdecl Lval<T> { *hash<LvalIn<list<T>>> m; *T x; }

# the type argument of the parent class is made when an object is compared with a wildcard
hashdecl Base { *int i; }
hashdecl UpIn<T> { *T v; }
hashdecl Up<T> inherits Base { *hash<UpIn<list<T>>> m; }
# no member uses the type argument, so that an object does not need it
class WildParent<T> { int get() { return 1; } }
class WildChild<T> inherits WildParent<hash<Up<T>>> { }

# as above for the choice between variants; each row has its own, as a type is made once
hashdecl Up1In<T> { *T v; }
hashdecl Up1<T> inherits Base { *hash<Up1In<list<T>>> m; }
hashdecl Up2In<T> { *T v; }
hashdecl Up2<T> inherits Base { *hash<Up2In<list<T>>> m; }
hashdecl Up3In<T> { *T v; }
hashdecl Up3<T> inherits Base { *hash<Up3In<list<T>>> m; }
hashdecl Up4In<T> { *T v; }
hashdecl Up4<T> inherits Base { *hash<Up4In<list<T>>> m; }
hashdecl Up5In<T> { *T v; }
hashdecl Up5<T> inherits Base { *hash<Up5In<list<T>>> m; }
hashdecl Up6In<T> { *T v; }
hashdecl Up6<T> inherits Base { *hash<Up6In<list<T>>> m; }
class WildChild1<T> inherits WildParent<hash<Up1<T>>> { }
class WildChild2<T> inherits WildParent<hash<Up2<T>>> { }
class WildChild3<T> inherits WildParent<hash<Up3<T>>> { }
class WildChild4<T> inherits WildParent<hash<Up4<T>>> { }
class WildChild5<T> inherits WildParent<hash<Up5<T>>> { }
class WildChild6<T> inherits WildParent<hash<Up6<T>>> { }

string sub wild(WildParent<? extends hash<Base>> x) { return "wildcard"; }
string sub wild(auto x) { return "auto"; }
class WildCalls {
    public { string made; }
    constructor(WildParent<? extends hash<Base>> x) { made = "wildcard"; }
    constructor(auto x) { made = "auto"; }
    string meth(WildParent<? extends hash<Base>> x) { return "wildcard"; }
    string meth(auto x) { return "auto"; }
    static string stat(WildParent<? extends hash<Base>> x) { return "wildcard"; }
    static string stat(auto x) { return "auto"; }
}

# each call matches the variant with the hashdecl best; another variant takes the argument too
string sub func<T>(*hash<Func<T>> h, T v) { return "hashdecl"; }
string sub func<T>(auto h, T v) { return "auto"; }

# a class of its own, as other rows make objects of the class below
class Made<T> {
    public { string made; }
    constructor(*hash<Ctor<T>> h) { made = "hashdecl"; }
    constructor(auto h) { made = "auto"; }
}

class Variants<T> {
    string meth(*hash<Meth<T>> h) { return "hashdecl"; }
    string meth(auto h) { return "auto"; }
    string name(*hash<Name<T>> h) { return "hashdecl"; }
    string name(auto h) { return "auto"; }
    static string stat(*hash<Stat<T>> h) { return "hashdecl"; }
    static string stat(auto h) { return "auto"; }
}

# the type argument of the class is that of the last argument when the method is called by its name
class NamedStatic<T> {
    static string stat(*hash<StatName<T>> h, T v) { return "hashdecl"; }
    static string stat(auto h, T v) { return "auto"; }
    static string args(*hash<StatArgs<T>> h, T v) { return "hashdecl"; }
    static string args(auto h, T v) { return "auto"; }
}

# makes a reference to a captured variable when there is no stack for the type of the variable either
string sub lvalue<T>(int refuse) {
    dbg_refuse_type_stack(refuse);
    *hash<Lval<T>> h;
    code get = auto sub () { return h; };
    dbg_refuse_type_stack(refuse);
    reference<auto> r = \h;
    return sprintf("made %y", !exists r && !exists get());
}

# uses the types of a generic hashdecl; there is no stack for the first one if refuse is 1; left is 1 if none was
# made here: the compiled modes can make a type when they compile this function
string sub refused<T>(string name, T v, int refuse, reference<int> left) {
    # an object whose constructor is chosen here
    *object o;
    auto n;
    try {
        if (name == "method" || name == "by name") {
            o = new Variants<T>();
        } else if (name == "wildcard") {
            o = new WildChild<T>();
        }
        dbg_refuse_type_stack(refuse);
        on_exit left = dbg_refuse_type_stack(0);
        switch (name) {
            case "map": { list<auto> e = (); return (map cast<hash<Map<T>>>($1), e).fullType(); }
            case "hash map": { list<auto> e = (); return (map {"a": cast<hash<HashMap<T>>>($1)}, e).fullType(); }
            case "hash map iterator": {
                list<auto> e = ();
                return (map {"a": cast<hash<HashMapIterator<T>>>($1)}, e.iterator()).fullType();
            }
            case "hash map list": {
                list<auto> l = ({"x": v},);
                return (map {"a": cast<hash<HashMapList<T>>>($1)}, l).fullType();
            }
            case "hash map select": {
                list<auto> e = ();
                return (map {"a": cast<hash<HashMapSelect<T>>>($1)}, e, exists $1).fullType();
            }
            case "hash map select iterator": {
                list<auto> e = ();
                return (map {"a": cast<hash<HashMapSelectIterator<T>>>($1)}, e.iterator(), exists $1).fullType();
            }
            # no element is taken
            case "hash map select list": {
                list<auto> l = ({"x": v},);
                return (map {"a": cast<hash<HashMapSelectList<T>>>($1)}, l, !exists $1).fullType();
            }
            case "new": { hash<New<T>> h(); return sprintf("made %y", h.typeCode() == NT_HASH); }
            case "cast": return sprintf("made %y", cast<hash<Cast<T>>>({"x": v}).x == v);
            case "local": { *hash<Local<T>> h = n; return sprintf("stored %y", !exists h); }
            case "nothing": { *hash<Nothing<T>> h; h = n; return sprintf("stored %y", !exists h); }
            case "instanceof": return sprintf("%y", v instanceof hash<Inst<T>>);
            case "wildcard": return sprintf("%y", o instanceof WildParent<? extends hash<Base>>);
            case "list": { list<hash<List<T>>> l = (); return sprintf("stored %d", l.size()); }
            case "function": return func<T>(n, v);
            case "method": return cast<Variants<T>>(o).meth(n);
            case "by name": return call_object_method(o, "name", n);
            case "static method": return Variants<T>::stat(n);
            case "static by name": return call_static_method("NamedStatic", "stat", n, v);
            case "static args by name": return call_static_method_args("NamedStatic", "args", (n, v));
            case "lvalue": return lvalue<T>(refuse);
            # the reference is only made here, not called
            case "reference": { code f = \took<hash<Ref<T>>>(); return sprintf("made %y", exists f); }
            case "constructor": return (new Made<T>(n)).made;
        }
        return "?";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a call with several variants, of which one takes a wildcard; left is 0 if the call needed a type and refuse was used
string sub wildCall(string name, auto x, int refuse, WildCalls c, reference<int> left) {
    try {
        dbg_refuse_type_stack(refuse);
        on_exit left = dbg_refuse_type_stack(0);
        switch (name) {
            case "function": return wild(x);
            case "method": return c.meth(x);
            case "static method": return WildCalls::stat(x);
            case "constructor": return (new WildCalls(x)).made;
            case "by name": return call_function("wild", x);
            case "method by name": return call_object_method(c, "meth", x);
        }
        return "?";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a variable that a closure captures is declared when there is no stack for its type, which is made when the function is
# called: the caller sets this
string sub captured<T>(T v, reference<int> left) {
    *hash<Member<T>> h;
    code set = sub (auto x) { h = x; };
    code get = auto sub () { return h; };
    left = dbg_refuse_type_stack(0);
    string rv;
    try {
        set(cast<hash<Member<T>>>({"x": v}));
        rv = "stored";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    return rv + (exists get() ? " value" : " nothing");
}

hashdecl Any<T> { *T x; }

# a variable with a right value whose type is refused; refuse is set for the variable of this call only
list<string> sub changed<T>(union<int, string, hash<Any<T>>> i, int refuse) {
    code get = auto sub () { return i; };
    code set = sub (auto x) { i = x; };
    list<string> rv = ();
    ++i;
    rv += sprintf("%y", get());
    i += 5;
    rv += sprintf("%y", get());
    --i;
    rv += sprintf("%y", get());
    i -= 2;
    rv += sprintf("%y", get());
    rv += attempt(sub () { i = 3; });
    rv += attempt(sub () { set("a"); });
    rv += attempt(sub () { assign(\i, 7); });
    rv += sprintf("%y", get());
    remove i;
    rv += sprintf("%y", get());
    rv += attempt(sub () { set(4); });
    rv += sprintf("%y", get());
    return rv;
}

# as changed() with a container
list<string> sub changedList<T>(*union<list<auto>, hash<Any<T>>> l, int refuse) {
    code get = auto sub () { return l; };
    list<string> rv = ();
    l[0] = 5;
    rv += sprintf("%y", get());
    push l, 3;
    rv += sprintf("%y", get());
    rv += attempt(sub () { l = (9,); });
    delete l;
    rv += sprintf("%y", get());
    rv += attempt(sub () { l[0] = 1; });
    rv += attempt(sub () { push l, 1; });
    rv += sprintf("%y", get().size());
    return rv;
}

# as changed() with a string: s/// puts a new value in the place of the one that the variable has
list<string> sub changedText<T>(union<string, hash<Any<T>>> s, int refuse) {
    code get = auto sub () { return s; };
    list<string> rv = ();
    s += "c";
    rv += sprintf("%y", get());
    rv += attempt(sub () { s =~ s/a/x/; });
    rv += sprintf("%y", get());
    return rv;
}

# a captured parameter that holds a reference
string sub changedReference<T>(reference<T> r, T v) {
    code set = sub () { r = v; };
    return attempt(set);
}

sub assign(reference<auto> r, auto v) {
    r = v;
}

string sub attempt(code f) {
    try {
        f();
        return "stored";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
%endif

sub main() {
    object o = new C<int>();
    # ordinary types: what the rows below give for a type that is just within the limits
    ordinary(o, o.next().next());
    savedLevels(o);
    variants();
    foreach string name in (PlainNames) {
        printf("plain %s: %s\n", name, plain(name, (1, NOTHING), 0));
    }
    printf("map member int: %s\n", mapMember<int>(1));
    printf("map member string: %s\n", mapMember<string>("a"));
    foreach hash<auto> code in (ParseCode.pairIterator()) {
        printf("parse %s: 2 %s\n", code.key, parseError(code.value, 2));
    }
%ifndef QoreDebug
    # the check of the library below needs its debug functions
    printf("no debug functions\n");
%else
    # nothing reaches a limit here: no other row runs if a refused type accepts a value
    list<string> wrong = dbg_refused_types_that_accept();
    if (wrong) {
        printf("wrong: %y\n", wrong);
        return;
    }
    # the refused parameter type of one variant is there before the call
    try {
        printf("refused variant: %y\n", dbg_call_with_refused_variant(1));
    } catch (hash<ExceptionInfo> ex) {
        printf("refused variant: %s\n", ex.err);
    }
    limits(o);
    stack();
    changes();
%endif
    printf("end\n");
}

sub ordinary(object o, object next) {
    foreach string method in (Methods) {
        printf("ordinary %s: next %s, other %s\n", method, result(o, method, next), result(o, method, 1));
    }
    printf("own list: %s %s\n", result(o, "ownList", o), result(o, "ownList", 1));
    printf("own list saved: %s\n", savedList(o));
}

# a list of the object's type is saved and restored with its type
string sub savedList(object o) {
    return savedValue(o.emptyList());
}

# a value is saved and restored with its type
string sub savedValue(auto x) {
    return restored(auto sub () {
        auto v = Serializable::deserialize((new Holder(x)).serialize()).v;
        return v.typeCode() == x.typeCode() && (x,).fullType() == (v,).fullType();
    });
}

# a type in serialized data has the limits of a type that is named by a string: fewer levels than a value's type can
# have; a value that could not be restored is not saved
string sub restored(code f) {
    try {
        return sprintf("%y", f());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == "SERIALIZATION-ERROR"
            && ex.desc =~ /(can be nested in at most 6 levels|can have a total of at most 256)/
            ? "not saved" : ex.err;
    }
}

# the types of the elements, of the values and of the object have the number of levels given
sub savedLevels(object o) {
    object v = o;
    for (int levels = 1; levels <= 8; ++levels) {
        if (levels == 1 || levels >= 6) {
            printf("saved levels %d: %s, %s, %s\n", levels, savedValue(v.emptyList()), savedValue(v.emptyHash()),
                savedValue(savedObject(v)));
        }
        v = v.next();
    }
    # both names have 6 levels: the first one has 256 types as they are counted, the second one 258
    C<union<int, string, date, binary>> u();
    v = u;
    for (int levels = 1; levels < 4; ++levels) {
        v = v.next();
    }
    printf("saved size: %s, %s\n", savedValue(v.next().emptyList()), savedValue(v.pair().emptyList()));
}

object sub savedObject<T>(C<T> v) {
    return new Saved<C<T>>();
}

%ifdef QoreDebug
sub limits(object o) {
    # the last object whose type is within the limits, and those before it
    list<object> objects = (o,);
    string err = "";
    while (objects.size() < 200) {
        try {
            objects += objects.last().next();
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
            break;
        }
    }
    printf("objects: %d %s\n", objects.size(), err);
    foreach string method in (Methods) {
        for (int i = 0; i < 3; ++i) {
            # the methods use the type of the last object here, which is used as any other type
            object below = objects[objects.size() - 3];
            object last = objects.last();
            printf("%s %d: next %s, other %s, limit %s %s\n", method, i, result(below, method, last),
                result(below, method, 1), result(last, method, last), result(last, method, 1));
        }
    }
    printf("own list: %s %s\n", result(objects.last(), "ownList", objects.last()),
        result(objects.last(), "ownList", 1));
    printf("own list saved: %s\n", savedList(objects.last()));
    # the type argument of the parent class is beyond a limit when the type of the object is not
    printf("parent: %s, limit %s\n", parentResults(new WildChild<int>()),
        parentResults(wildChild(objects[objects.size() - 2])));
    # the methods and the members have types that accept no value; the type of the object is within the limits
    foreach hash<auto> code in (ParseCode.pairIterator()) {
        printf("parse %s: %d %s\n", code.key, objects.size(), parseError(code.value, objects.size()));
    }
    foreach object value in ((o, objects[objects.size() - 2])) {
        object s = saved(value);
        printf("saved: %s, %s\n", restored(auto sub () {
            object v = Serializable::deserialize(s.serialize());
            return s.fullType() == v.fullType() && !v.testType(1);
        }), result(s, "testType", 1));
    }
}

object sub wildChild<T>(T v) {
    return new WildChild<T>();
}

# a type argument that is beyond a limit cannot be told from the bound of a wildcard, but from any other type
string sub parentResults(object o) {
    return sprintf("%s %y %y", given(string sub () {
        return sprintf("%y", o instanceof WildParent<? extends hash<Base>>);
    }), o instanceof WildParent<int>, o instanceof Holder);
}

object sub saved<T>(T v) {
    return new Saved<T>();
}

sub stack() {
    foreach string name in (("new", "cast", "local", "nothing", "instanceof", "list", "function", "method", "by name",
            "static method", "static by name", "static args by name", "constructor", "map", "hash map",
            "hash map iterator", "hash map list", "hash map select", "hash map select iterator",
            "hash map select list", "reference", "lvalue", "wildcard")) {
        # the same code without enough stack, then with it
        foreach int refuse in ((1, 1, 1, 0, 0)) {
            int left = 0;
            int left_str = 0;
            string rv = refused<int>(name, 1, refuse, \left);
            string rv_str = refused<string>(name, "a", refuse, \left_str);
            printf("stack %s: %d unused %d %d %s; %s\n", name, refuse, left, left_str, rv, rv_str);
        }
    }
    hash<string, code> make = {
        "function": object sub () { return new WildChild1<int>(); },
        "method": object sub () { return new WildChild2<int>(); },
        "static method": object sub () { return new WildChild3<int>(); },
        "constructor": object sub () { return new WildChild4<int>(); },
        "by name": object sub () { return new WildChild5<int>(); },
        "method by name": object sub () { return new WildChild6<int>(); },
    };
    WildCalls calls(1);
    foreach string name in (keys make) {
        foreach int refuse in ((1, 1, 0)) {
            int left = 0;
            # the call site has chosen a variant for another value before
            string other = wildCall(name, 1, 0, calls, \left);
            string rv = wildCall(name, make{name}(), refuse, calls, \left);
            printf("wildcard %s: %d unused %d %s %s\n", name, refuse, left, other, rv);
        }
    }
    foreach int refuse in ((1, 1, 0, 0)) {
        int left = 0;
        int left_str = 0;
        dbg_refuse_type_stack(refuse);
        string rv = captured<int>(1, \left);
        dbg_refuse_type_stack(refuse);
        string rv_str = captured<string>("a", \left_str);
        printf("stack captured: %d unused %d %d %s; %s\n", refuse, left, left_str, rv, rv_str);
    }
    # ordinary types: each is refused at most while there is no stack for it
    foreach string name in (PlainNames) {
        foreach int refuse in ((1, 1, 0, 0)) {
            printf("plain stack %s: %d %s\n", name, refuse, plain(name, (1, NOTHING), refuse));
        }
    }
}

sub changes() {
    foreach int refuse in ((1, 0)) {
        dbg_refuse_captured_type(refuse.toBool());
        printf("changed: %d %s\n", refuse, changed<string>(1, refuse).join(", "));
        dbg_refuse_captured_type(refuse.toBool());
        printf("changed list: %d %s\n", refuse, changedList<string>((1, 2), refuse).join(", "));
        dbg_refuse_captured_type(refuse.toBool());
        printf("changed text: %d %s\n", refuse, changedText<string>("ab", refuse).join(", "));
        int i = 1;
        dbg_refuse_captured_type(refuse.toBool());
        printf("changed reference: %d %s %d\n", refuse, changedReference<int>(\i, 5), i);
        dbg_refuse_captured_type(False);
    }
}
%endif

main();
