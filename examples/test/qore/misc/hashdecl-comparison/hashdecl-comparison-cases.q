#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the cases of hashdecl-comparison.qtest: prints one "name=result" line per case; the argument is the path of
# HashdeclComparisonModule.qm

%modern
# required for Program::loadApplyToUserModule()
%allow-injection

# the functions that each source has after its declarations, for a hashdecl A with the member i
const Functions = "
public int sub take(hash<A> h) {
    return h.i;
}

public hash<A> sub make() {
    return <A>{};
}

public string sub takeAuto(auto v) {
    try {
        hash<A> h = v;
        return \"yes\" + h.i;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

public string sub takeInList(list<auto> l) {
    return takeAuto(l[0]);
}

public string sub takeInHash(hash<auto> h) {
    return takeAuto(h.v);
}

public class Holder {
    public {
        *hash<A> m;
    }

    set(auto v) {
        m = v;
    }
}

public string sub takeMember(auto v) {
    Holder holder();
    try {
        holder.set(v);
        return \"yes\" + holder.m.i;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

public sub throwIt() {
    throw \"VALUE\", \"a value\", <A>{};
}
";

# not public, so that the other Programs do not inherit it
hashdecl A {
    int i = 1;
    *list<hash<A>> l;
}

# the stores of a hash and of a list of hashes, as code of this script, which can be compiled, for its own hashdecl A
int sub listArgument(list<hash<A>> l) {
    return l.size();
}

list<hash<A>> sub listReturn(auto v) {
    return v;
}

# the same for a hashdecl of this script that has a parent; not public either
hashdecl Parent {
    int p = 1;
}

hashdecl Child inherits Parent {
    int i = 1;
}

class ChildHolder {
    public {
        *hash<Child> m;
    }
}

int sub childArgument(hash<Child> h) {
    return h.p + 1;
}

hash<Child> sub childReturn(auto v) {
    return v;
}

string sub storeChild(string op, auto v) {
    try {
        switch (op) {
            case "assign": {
                hash<Child> h = v;
                return "yes" + (h.p + 1);
            }
            case "argument": {
                return "yes" + childArgument(v);
            }
            case "return": {
                return "yes" + (childReturn(v).p + 1);
            }
            case "member": {
                ChildHolder holder();
                holder.m = v;
                return "yes" + (holder.m.p + 1);
            }
            case "list": {
                list<hash<Child>> l = (v,);
                return "yes" + (l[0].p + 1);
            }
            case "push": {
                list<hash<Child>> l();
                push l, v;
                return "yes" + (l[0].p + 1);
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "?";
}

string sub store(string op, auto v, auto vl) {
    try {
        switch (op) {
            case "assign": {
                hash<A> h = v;
                return "yes" + h.i;
            }
            case "member": {
                hash<string, hash<A>> h();
                h.k = v;
                return "yes" + h.k.i;
            }
            case "push": {
                list<hash<A>> l();
                push l, v;
                return "yes" + l.size();
            }
            case "unshift": {
                list<hash<A>> l = (<A>{},);
                unshift l, v;
                return "yes" + l.size();
            }
            case "plus-element": {
                list<hash<A>> l = (<A>{},);
                l += v;
                return "yes" + l.size();
            }
            case "plus-list": {
                list<hash<A>> l = (<A>{},);
                l += vl;
                return "yes" + l.size();
            }
            case "plus-hash": {
                hash<string, hash<A>> h();
                h += {"k": v};
                return "yes" + h.k.i;
            }
            case "splice": {
                list<hash<A>> l = (<A>{}, <A>{});
                splice l, 0, 1, v;
                return "yes" + l.size();
            }
            case "splice-list": {
                list<hash<A>> l = (<A>{},);
                splice l, 0, 0, vl;
                return "yes" + l.size();
            }
            case "element": {
                list<hash<A>> l = (<A>{},);
                l[0] = v;
                return "yes" + l[0].i;
            }
            case "list": {
                list<hash<A>> l = vl;
                return "yes" + l.size();
            }
            case "argument": {
                return "yes" + listArgument(vl);
            }
            case "return": {
                return "yes" + listReturn(vl).size();
            }
            case "auto-list": {
                list<hash<A>> t = (<A>{},);
                auto l = t;
                l += v;
                return "yes" + l.size() + " " + l.fullType();
            }
            case "cast": {
                return "yes" + cast<hash<A>>(v).i;
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "?";
}

# the same code for the other Programs
const StoreFunctions = "
public int sub listArgument(list<hash<A>> l) {
    return l.size();
}

public list<hash<A>> sub listReturn(auto v) {
    return v;
}

public string sub store(string op, auto v, auto vl) {
    try {
        switch (op) {
            case \"assign\": {
                hash<A> h = v;
                return \"yes\" + h.i;
            }
            case \"member\": {
                hash<string, hash<A>> h();
                h.k = v;
                return \"yes\" + h.k.i;
            }
            case \"push\": {
                list<hash<A>> l();
                push l, v;
                return \"yes\" + l.size();
            }
            case \"unshift\": {
                list<hash<A>> l = (<A>{},);
                unshift l, v;
                return \"yes\" + l.size();
            }
            case \"plus-element\": {
                list<hash<A>> l = (<A>{},);
                l += v;
                return \"yes\" + l.size();
            }
            case \"plus-list\": {
                list<hash<A>> l = (<A>{},);
                l += vl;
                return \"yes\" + l.size();
            }
            case \"plus-hash\": {
                hash<string, hash<A>> h();
                h += {\"k\": v};
                return \"yes\" + h.k.i;
            }
            case \"splice\": {
                list<hash<A>> l = (<A>{}, <A>{});
                splice l, 0, 1, v;
                return \"yes\" + l.size();
            }
            case \"splice-list\": {
                list<hash<A>> l = (<A>{},);
                splice l, 0, 0, vl;
                return \"yes\" + l.size();
            }
            case \"element\": {
                list<hash<A>> l = (<A>{},);
                l[0] = v;
                return \"yes\" + l[0].i;
            }
            case \"list\": {
                list<hash<A>> l = vl;
                return \"yes\" + l.size();
            }
            case \"argument\": {
                return \"yes\" + listArgument(vl);
            }
            case \"return\": {
                return \"yes\" + listReturn(vl).size();
            }
            case \"auto-list\": {
                list<hash<A>> t = (<A>{},);
                auto l = t;
                l += v;
                return \"yes\" + l.size() + \" \" + l.fullType();
            }
            case \"cast\": {
                return \"yes\" + cast<hash<A>>(v).i;
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return \"?\";
}
";

# a hashdecl A with a parent
const ParentSource = "public hashdecl P { int p; }\npublic hashdecl A inherits P { int i = 1; }\n";

const Stores = ("assign",
    "member",
    "push",
    "unshift",
    "plus-element",
    "plus-list",
    "plus-hash",
    "splice",
    "splice-list",
    "element",
    "list",
    "argument",
    "return",
    "auto-list",
    "cast");

# the hashdecl A of this script
const OwnSource = "public hashdecl A { int i = 1; *list<hash<A>> l; }\n";

# the operations of storeChild()
const ChildStores = ("assign", "argument", "return", "member", "list", "push");

# the hashdecls Parent and Child of this script
const ChildSource = "public hashdecl Parent { int p = 1; }\npublic hashdecl Child inherits Parent { int i = 1; }\n";

# the threads of the case of the same name
const Threads = 6;

Program sub get_program(string decls, *string functions) {
    Program p(PO_NEW_STYLE);
    p.parse("%modern\n" + decls + (functions ?? Functions), "declarations");
    return p;
}

# the result for a call that does not accept its argument
string sub refused(string err) {
    return err == "RUNTIME-OVERLOAD-ERROR" || err == "RUNTIME-TYPE-ERROR" ? "no" : err;
}

# gives the value that make() of one Program returns to take() of the other one; the names can have a suffix
string sub pass(Program from, Program to, string suffix = "") {
    try {
        return "yes" + to.callFunction("take" + suffix, from.callFunction("make" + suffix));
    } catch (hash<ExceptionInfo> ex) {
        return refused(ex.err);
    }
}

# compares the hashdecl A of two sources in both directions, and each one again
string sub compare_sources(string x, string y) {
    Program a = get_program(x);
    Program b = get_program(y);
    list<string> l = (pass(a, b), pass(b, a), pass(a, b), pass(b, a));
    return l[0] == l[1] && l[0] == l[2] && l[0] == l[3] ? l[0] : l.join(",");
}

string sub same(string x) {
    return compare_sources(x, x);
}

# a hashdecl A0 (named A) that leads over the others to the last one, whose member has the given type
string sub chain(int size, int references, string last) {
    list<string> l = ();
    for (int i = 0; i < size; ++i) {
        string str = sprintf("public hashdecl A%s { int i = 1;", i ? i.toString() : "");
        if (i == size - 1) {
            str += sprintf(" *%s z;", last);
        } else {
            for (int j = 0; j < references; ++j) {
                str += sprintf(" *hash<A%d> r%d;", i + 1, j);
            }
        }
        push l, str + " }\n";
    }
    return l.join("");
}

# a member with a type nested in lists
string sub nested(int depth, string type) {
    return sprintf("public hashdecl A { int i = 1; *%s%s%s n; }\n", strmul("list<", depth), type,
        strmul(">", depth));
}

sub result(string name, string value) {
    printf("%s=%s\n", name, value);
}

sub same_declarations() {
    result("plain", same("public hashdecl A { int i = 1; }"));
    result("self", same("public hashdecl A { *hash<A> a; int i = 1; }"));
    result("self-list", same("public hashdecl A { *list<hash<A>> l; int i = 1; }"));
    result("self-softlist", same("public hashdecl A { *softlist<hash<A>> l; int i = 1; }"));
    result("self-hash", same("public hashdecl A { *hash<string, hash<A>> h; int i = 1; }"));
    result("self-code", same("public hashdecl A { *code<hash<A>(hash<A>, int)> c; int i = 1; }"));
    result("self-union", same("public hashdecl A { union<int, hash<A>, string> u = 1; int i = 1; }"));
    result("self-often", same("public hashdecl A { *hash<A> a; *list<hash<A>> l; *hash<A> b; int i = 1; }"));
    result("cycle-two", same("public hashdecl A { *hash<B> b; int i = 1; }\n"
        "public hashdecl B { *hash<A> a; *hash<B> b; }"));
    result("cycle-three", same("public hashdecl A { *hash<B> b; int i = 1; }\n"
        "public hashdecl B { *list<hash<C>> c; }\npublic hashdecl C { *hash<string, hash<A>> a; int z; }"));
    result("inherited", same("public hashdecl P { *hash<A> a; int p; }\n"
        "public hashdecl A inherits P { *hash<P> q; *hash<A> b; int i = 1; }"));
    result("generic-argument", same("public hashdecl H<T> { T v; *list<T> l; }\n"
        "public hashdecl A { *hash<H<hash<A>>> h; int i = 1; }"));
    result("nested", same(nested(8, "hash<A>")));
}

sub different_declarations() {
    string self = "public hashdecl A { *hash<A> a; int i = 1; int z; }";
    result("type-behind", compare_sources(self, "public hashdecl A { *hash<A> a; int i = 1; string z; }"));
    result("type-before", compare_sources("public hashdecl A { int z; *hash<A> a; int i = 1; }",
        "public hashdecl A { string z; *hash<A> a; int i = 1; }"));
    result("name-behind", compare_sources(self, "public hashdecl A { *hash<A> a; int i = 1; int y; }"));
    result("less-members", compare_sources(self, "public hashdecl A { *hash<A> a; int i = 1; }"));
    result("other-order", compare_sources(self, "public hashdecl A { int i = 1; *hash<A> a; int z; }"));
    result("self-type", compare_sources("public hashdecl A { *hash<A> a; int i = 1; }",
        "public hashdecl A { *list<hash<A>> a; int i = 1; }"));
    result("self-or-nothing", compare_sources("public hashdecl A { *list<hash<A>> a; int i = 1; }",
        "public hashdecl A { *list<*hash<A>> a; int i = 1; }"));
    result("code-argument", compare_sources("public hashdecl A { *code<hash<A>(hash<A>, int)> c; int i = 1; }",
        "public hashdecl A { *code<hash<A>(hash<A>, string)> c; int i = 1; }"));
    # the hashdecls that lead back to A are the same up to the last one
    string head = "public hashdecl A { *hash<B> b; int i = 1; }\npublic hashdecl B { *hash<A> a; *hash<C> c; }\n";
    result("cycle-deep", compare_sources(head + "public hashdecl C { *hash<A> a; *hash<B> b; int z; }",
        head + "public hashdecl C { *hash<A> a; *hash<B> b; string z; }"));
    result("cycle-other-way", compare_sources(head + "public hashdecl C { *hash<A> x; *hash<B> y; }",
        head + "public hashdecl C { *hash<B> x; *hash<A> y; }"));
    result("cycle-names", compare_sources(head + "public hashdecl C { *hash<A> a; }",
        "public hashdecl A { *hash<B> b; int i = 1; }\npublic hashdecl B { *hash<A> a; *hash<D> c; }\n"
        "public hashdecl D { *hash<A> a; }"));
    # the second hashdecl has the same name and members in another namespace
    string ns = "public hashdecl A { *hash<%s::B> b; int i = 1; }\n"
        "public namespace %s { public hashdecl B { *hash<A> a; } }\n";
    result("namespace-same", same(sprintf(ns, "N", "N")));
    result("namespace", compare_sources(sprintf(ns, "N", "N"), sprintf(ns, "M", "M")));
    # the second reference to the hashdecl that differs is met when it is on the list already
    result("met-twice", compare_sources("public hashdecl A { *hash<B> b; *hash<B> c; int i = 1; }\n"
        "public hashdecl B { *hash<A> a; int z; }", "public hashdecl A { *hash<B> b; *hash<B> c; int i = 1; }\n"
        "public hashdecl B { *hash<A> a; string z; }"));
    result("nested-type", compare_sources(nested(8, "hash<A>") + "public hashdecl B { int i = 1; }",
        nested(8, "hash<B>") + "public hashdecl B { int i = 1; }"));
    # the types of a union are compared in their order: when this is changed, the comparison of hashdecls must be, too
    # (see HashDeclComparison in lib/TypedHashDecl.cpp)
    result("union-order", compare_sources("public hashdecl A { union<int, hash<A>, string> u = 1; int i = 1; }",
        "public hashdecl A { union<string, hash<A>, int> u = 1; int i = 1; }"));
}

# a chain of parents: A inherits P0, which inherits P1, and so on to the last one, which has the given member
string sub parents(int size, string last) {
    list<string> l = ("public hashdecl A inherits P0 { int i = 1; }\n",);
    for (int i = 0; i < size; ++i) {
        push l, i == size - 1 ? sprintf("public hashdecl P%d { %s }\n", i, last)
            : sprintf("public hashdecl P%d inherits P%d { int m%d; }\n", i, i + 1, i);
    }
    return l.join("");
}

# inherited members are members, too: the parents are compared as the hashdecls that the members name are
sub inherited_declarations() {
    string a = "public hashdecl A inherits P { int i = 1; }";
    string p = "public hashdecl P { int p; }\n";
    result("parent-same", same(p + a));
    result("parent-type", compare_sources(p + a, "public hashdecl P { string p; }\n" + a));
    result("parent-member", compare_sources(p + a, "public hashdecl P { int q; }\n" + a));
    result("parent-more-members", compare_sources(p + a, "public hashdecl P { int p; int q; }\n" + a));
    result("parent-name", compare_sources(p + a,
        "public hashdecl Q { int p; }\npublic hashdecl A inherits Q { int i = 1; }"));
    result("parent-none", compare_sources(p + a, p + "public hashdecl A { int i = 1; }"));
    result("parent-as-member", compare_sources(p + a, "public hashdecl A { int p; int i = 1; }"));
    string ns = "public namespace %s { public hashdecl P { int p; } }\n"
        "public hashdecl A inherits %s::P { int i = 1; }\n";
    result("parent-namespace-same", same(sprintf(ns, "N", "N")));
    result("parent-namespace", compare_sources(sprintf(ns, "N", "N"), sprintf(ns, "M", "M")));
    # the members of the child name its parent and itself
    string self = "public hashdecl P { int p; }\n"
        "public hashdecl A inherits P { *hash<P> x; *hash<A> y; int i = 1; }";
    result("parent-self-same", same(self));
    result("parent-self", compare_sources(self, replace(self, "int p;", "string p;")));
    # the members of the parent name the child
    p = "public hashdecl P { *hash<A> x; int p; }\n";
    result("parent-names-child-same", same(p + a));
    result("parent-names-child", compare_sources(p + a, replace(p, "int p;", "string p;") + a));
    # two hashdecls with the same parent
    string twice = "public hashdecl P { int p; }\npublic hashdecl B inherits P { int b; }\n"
        "public hashdecl A inherits P { *hash<B> b; int i = 1; }";
    result("parent-twice-same", same(twice));
    result("parent-twice", compare_sources(twice, replace(twice, "int p;", "string p;")));
    # the parent of a hashdecl that a member names
    string behind = "public hashdecl P { int p; }\npublic hashdecl B inherits P { int b; }\n"
        "public hashdecl A { *hash<B> b; int i = 1; }";
    result("parent-behind-same", same(behind));
    result("parent-behind", compare_sources(behind, replace(behind, "int p;", "string p;")));
    # a concrete declaration of a generic hashdecl as the parent
    string generic = "public hashdecl G<T> { T p; }\npublic hashdecl A inherits G<int> { int i = 1; }";
    result("parent-generic-same", same(generic));
    result("parent-generic", compare_sources(generic, replace(generic, "G<int>", "G<string>")));
    # a generic hashdecl that names its type parameter only for its parent: two such declarations are different, as each
    # has a type parameter of its own; their concrete declarations with the same type arguments are the same type
    string parameter = "public hashdecl P<T> { *T p; }\npublic hashdecl G<T> inherits P<T> { int i = 1; }\n"
        "public hashdecl L inherits G<int> { int l = 1; }";
    string functions = "
public int sub take(hash<G<int>> h) { return h.i; }
public hash<G<int>> sub make() { hash<G<int>> h(); return h; }
public int sub takeAny(hash<G<?>> h) { return h.i; }
public hash<G<int>> sub makeAny() { hash<G<int>> h(); return h; }
public int sub takeParent(hash<G<int>> h) { return h.i; }
public hash<L> sub makeParent() { hash<L> h(); return h; }
";
    Program x = get_program(parameter, functions);
    Program y = get_program(parameter, functions);
    result("parent-parameter", (map pass(x, x, $1) + ":" + pass(x, y, $1) + ":" + pass(y, x, $1),
        ("", "Any", "Parent")).join(","));
    # chains of parents
    result("parents-same", same(parents(3, "int p;")));
    result("parents-last", compare_sources(parents(3, "int p;"), parents(3, "string p;")));
    result("parents-middle", compare_sources(parents(3, "int p;"), replace(parents(3, "int p;"), "int m1;",
        "string m1;")));
    result("parents-less", compare_sources(parents(3, "int m2;"), parents(4, "int p;")));
    result("parents-many-same", same(parents(500, "int p;")));
    result("parents-many", compare_sources(parents(500, "int p;"), parents(500, "string p;")));
    result("parents-many-back", same(parents(500, "*hash<A> p;")));
}

# a hashdecl that is equal and one that is not, of the same two Programs, in each order
sub parts() {
    string head = "public hashdecl A { *hash<B> b; int i = 1; }\npublic hashdecl B { *hash<C> c; *hash<B> b; }\n";
    string functions = "
public int sub take(hash<A> h) { return 1; }
public hash<A> sub make() { return <A>{}; }
public int sub takeB(hash<B> h) { return 1; }
public hash<B> sub makeB() { return <B>{}; }
public int sub takeC(hash<C> h) { return 1; }
public hash<C> sub makeC() { return <C>{}; }
public int sub takeD(hash<D> h) { return 1; }
public hash<D> sub makeD() { return <D>{}; }
";
    string tail = "public hashdecl D { *hash<D> d; }\n";
    Program a = get_program(head + "public hashdecl C { *hash<B> b; *hash<D> d; int z; }\n" + tail, functions);
    Program b = get_program(head + "public hashdecl C { *hash<B> b; *hash<D> d; string z; }\n" + tail, functions);
    list<string> l = ();
    foreach string order in ("ABCD", "DCBA", "BDAC") {
        string str = order + ":";
        for (int i = 0; i < order.size(); ++i) {
            string name = order[i];
            string suffix = name == "A" ? "" : name;
            try {
                b.callFunction("take" + suffix, a.callFunction("make" + suffix));
                str += "yes";
            } catch (hash<ExceptionInfo> ex) {
                str += refused(ex.err);
            }
        }
        push l, str;
    }
    result("parts", l.join(","));
}

# the comparison takes a step for each pair of hashdecls, not for each way to it
sub many_declarations() {
    result("chain", same(chain(1000, 1, "int")));
    result("chain-different", compare_sources(chain(1000, 1, "int"), chain(1000, 1, "string")));
    result("chain-back", same(chain(1000, 1, "hash<A>")));
    result("double", same(chain(40, 2, "int")));
    result("double-different", compare_sources(chain(40, 2, "int"), chain(40, 2, "string")));
    result("double-back", same(chain(40, 2, "hash<A>")));
}

# a value of a hashdecl that arrives in other ways than a typed argument
sub ways() {
    foreach hash<auto> i in ({
        "same": "public hashdecl A { *hash<A> a; int i = 1; int z; }",
        "different": "public hashdecl A { *hash<A> a; int i = 1; string z; }",
    }.pairIterator()) {
        Program a = get_program("public hashdecl A { *hash<A> a; int i = 1; int z; }");
        Program b = get_program(i.value);
        auto v = a.callFunction("make");
        auto thrown;
        try {
            a.callFunction("throwIt");
        } catch (hash<ExceptionInfo> ex) {
            thrown = ex.arg;
        }
        list<string> l = (
            b.callFunction("takeAuto", v),
            b.callFunction("takeInList", (v,)),
            b.callFunction("takeInHash", {"v": v}),
            b.callFunction("takeMember", v),
            b.callFunction("takeAuto", thrown),
        );
        result("ways-" + i.key, l.join(","));
    }
}

# classes with members and methods whose types name the hashdecl and the class
sub classes() {
    string src = "public hashdecl A { *hash<A> a; int i = 1; }
public class C {
    public {
        *hash<A> h;
        *C next;
    }
    hash<A> get(*hash<A> x, *C c) {
        return x ?? <A>{};
    }
    C me(*C c) {
        return self;
    }
}
public int sub takeC(C c) {
    return c.get(c.h, c.me(c)).i;
}
public C sub makeC() {
    C c();
    c.h = <A>{\"a\": <A>{}, \"i\": 3};
    c.next = new C();
    return c;
}
";
    Program a = get_program(src);
    Program b = get_program(src);
    result("class", "yes" + b.callFunction("takeC", a.callFunction("makeC")));
    # a member with the type of a class of the same declarations, in hashdecls that name themselves
    result("class-member", same(replace(src, "public hashdecl A { ", "public hashdecl A { *C c; ")));
}

# the hashdecl of a module in Programs that loaded the module before and after it was loaded again: the Programs have
# two declarations of it
sub modules(string path) {
    code get = Program sub () {
        Program p(PO_NEW_STYLE);
        p.loadModule("HashdeclComparisonModule");
        p.parse("%modern
public int sub take(hash<ModuleInfo> h) {
    return h.parts.size();
}

public hash<ModuleInfo> sub make() {
    return <ModuleInfo>{\"parts\": (<ModuleInfo>{},)};
}

public int sub takeChild(hash<ModuleChild> h) {
    return h.parts.size();
}

public hash<ModuleChild> sub makeChild() {
    return <ModuleChild>{\"parts\": (<ModuleInfo>{},)};
}
", "module");
        return p;
    };
    # the Program is the module's afterwards
    code load = sub () {
        Program p(PO_NEW_STYLE | PO_ALLOW_INJECTION);
        p.loadApplyToUserModule(path, True);
    };

    load();
    Program a = get();
    Program b = get();
    result("module", pass(a, b) + "," + pass(b, a));
    load();
    Program c = get();
    result("module-again", pass(a, c) + "," + pass(c, a));
    # the same for a hashdecl with a parent
    result("module-child", pass(a, b, "Child") + "," + pass(b, a, "Child"));
    result("module-child-again", pass(a, c, "Child") + "," + pass(c, a, "Child"));
}

# a hash of a hashdecl of one Program stored in typed values of another one in different ways
sub stores() {
    string make = "public hash<A> sub make() { return <A>{}; }\n";
    string other = "public hashdecl A { int i = 1; %s m; }\npublic hashdecl B { int i = 1; }\n";
    foreach hash<auto> i in ({
        "plain": "*list<hash<B>>",
        "list": "*list<hash<A>>",
        "hash": "*hash<string, hash<A>>",
        "reference": "*reference<hash<A>>",
        "union": "*union<int, hash<A>, string>",
        "difference": NOTHING,
    }.pairIterator()) {
        string type = i.value ?? "*list<hash<A>>";
        Program a = get_program(sprintf(other, type), make);
        Program b = get_program(sprintf(i.value ? other : replace(other, "m; }", "m; int z; }"), type),
            StoreFunctions);
        auto v = a.callFunction("make");
        result("stores-" + i.key, (map b.callFunction("store", $1, v, (v,)), Stores).join(","));
    }
    # stored by the code of this script
    foreach string src in (OwnSource, replace(OwnSource, "l; }", "l; int z; }")) {
        auto v = get_program(src, make).callFunction("make");
        result("stores-own" + ($# ? "-difference" : ""), (map store($1, v, (v,)), Stores).join(","));
    }
    # a hash of a hashdecl whose parent is the same or differs
    foreach string src in (ParentSource, replace(ParentSource, "int p;", "string p;")) {
        Program a = get_program(src, make);
        Program b = get_program(ParentSource, StoreFunctions + make);
        Program c = get_program(src, StoreFunctions);
        auto v = a.callFunction("make");
        string name = "stores-parent" + ($# ? "-difference" : "");
        result(name, (map b.callFunction("store", $1, v, (v,)), Stores).join(","));
        v = b.callFunction("make");
        result(name + "-back", (map c.callFunction("store", $1, v, (v,)), Stores).join(","));
    }
    make = "public hash<Child> sub make() { return <Child>{}; }\n";
    foreach string src in (ChildSource, replace(ChildSource, "int p = 1;", "string p = \"1\";")) {
        auto v = get_program(src, make).callFunction("make");
        result("stores-child" + ($# ? "-difference" : ""), (map storeChild($1, v), ChildStores).join(","));
    }
}

# the type of a list of a Program that was deleted is compared with that of a hash of another Program: the comparison
# reads the hashdecls that the members name, and the parents
sub deleted_programs() {
    string functions = "public list<hash<A>> sub makeList() { list<hash<A>> l = (); return l; }
public hash<A> sub make() { return <A>{}; }
";
    string rest = "public class C { public { int x = 1; } }
public hashdecl G<T> { *T v; int g = 1; }
public hashdecl B { *hash<D> d; }
public hashdecl D { int z; }
";
    foreach hash<auto> i in ({
        "members": "public hashdecl A { int i = 1; *hash<B> b; *hash<G<C>> c; }\n" + rest,
        "parent": "public hashdecl P { *hash<B> b; int p; }\npublic hashdecl A inherits P { int i = 1; }\n" + rest,
        "parents": "public hashdecl P inherits D { int p; }\npublic hashdecl A inherits P { int i = 1; }\n" + rest,
        "parent-generic": "public hashdecl A inherits G<int> { int i = 1; }\n" + rest,
    }.pairIterator()) {
        list<string> l = ();
        # the member that differs belongs to a hashdecl that the comparison reaches
        string other = i.key == "parent-generic"
            ? replace(i.value, "int g = 1;", "string g = \"1\";")
            : replace(i.value, "int z;", "string z;");
        foreach string src in (i.value, other) {
            # the first Program is deleted when its list has been made
            list<auto> hashes = get_program(i.value, functions).callFunction("makeList");
            Program p = get_program(src, functions);
            try {
                hashes += p.callFunction("make");
                push l, "yes" + hashes.size();
            } catch (hash<ExceptionInfo> ex) {
                push l, refused(ex.err);
            }
        }
        result("deleted-" + i.key, l.join(","));
    }
}

# the same two hashdecls compared by threads at the same time, in both directions
sub threads() {
    string head = "public hashdecl A { *hash<B> b; int i = 1; }\npublic hashdecl B { *hash<A> a; *hash<B> b;";
    Program a = get_program(head + " int z; }");
    Program b = get_program(head + " int z; }");
    Program c = get_program(head + " string z; }");
    Counter ready(Threads);
    Counter done(Threads);
    Queue errors();
    for (int t = 0; t < Threads; ++t) {
        int n = t;
        background sub () {
            on_exit done.dec();
            ready.dec();
            ready.waitForZero();
            for (int i = 0; i < 100; ++i) {
                string str = n % 2 ? pass(a, b) + pass(b, a) + pass(a, c) : pass(c, b) + pass(b, a) + pass(a, b);
                if (str != (n % 2 ? "yes1yes1no" : "noyes1yes1")) {
                    errors.push(str);
                    break;
                }
            }
        }();
    }
    done.waitForZero();
    result("threads", errors.empty() ? "yes" : errors.get());
}

same_declarations();
different_declarations();
inherited_declarations();
parts();
many_declarations();
ways();
classes();
modules(ARGV[0]);
stores();
deleted_programs();
threads();
