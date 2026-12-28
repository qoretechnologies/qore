# the value of += on untyped locals that hold or take a container: any and auto! take it without its complex type, and
# the local and the value of the operation are the same; locals of functions, top-level locals and locals that hold a
# reference; run by ../reference-local-plus-equals-read.qtest

# Copyright 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references

hashdecl Point {
    int x = 1;
    int y = 2;
}

hashdecl Point3 inherits Point {
    int z = 3;
}

class Marker {
    public {
        string name;
        *code f;
    }
    constructor(string name, *code f) {
        self.name = name;
        self.f = f;
    }
    destructor() {
        printf("  destructor %s\n", name);
        if (f) {
            f();
        }
    }
}

our auto weak;

list<auto> sub weak_list() {
    list<auto> l = (1, "a");
    weak := l;
    return l;
}

string sub show(auto v) {
    return sprintf("<%s> %y", v.fullType(), v);
}

auto sub operand(int i) {
    switch (i) {
        case 0: return <Point>{"x": 5};
        case 1: return <Point3>{};
        case 2: {
            list<int> l = (1, 2);
            return l;
        }
        case 3: {
            hash<string, int> h = {"x": 7, "n": 8};
            return h;
        }
        case 4: return {"x": "str"};
        case 5: return ("a", 1.5);
        case 6: {
            list<hash<Point>> l = (<Point>{},);
            return l;
        }
        case 7: return binary("ab");
        case 8: return NOTHING;
        case 9: return NULL;
        case 10: return 3;
        case 11: return {};
        case 12: return ();
    }
    return "s";
}

const Operands = 14;

sub test_auto(int s, int o) {
    auto x = operand(s);
    auto r = (x += operand(o));
    string str = sprintf("%s = %s", show(r), show(x));
    r = (x += operand(o));
    printf("auto %d %d: %s; %s = %s\n", s, o, str, show(r), show(x));
}

sub test_any(int s, int o) {
    any x = operand(s);
    any r = (x += operand(o));
    string str = sprintf("%s = %s", show(r), show(x));
    r = (x += operand(o));
    printf("any %d %d: %s; %s = %s\n", s, o, str, show(r), show(x));
}

sub test_auto_nn(int s, int o) {
    auto! x = operand(s);
    auto r = (x += operand(o));
    string str = sprintf("%s = %s", show(r), show(x));
    r = (x += operand(o));
    printf("auto! %d %d: %s; %s = %s\n", s, o, str, show(r), show(x));
}

sub test_try(int s, int o) {
    auto a = operand(s);
    any b = operand(s);
    auto! c = operand(s);
    try {
        string str = show(a += operand(o)) + "; " + show(b += operand(o)) + "; " + show(c += operand(o));
        printf("try %d %d: %s; %s; %s; %s\n", s, o, str, show(a), show(b), show(c));
    } catch (hash<ExceptionInfo> ex) {
        printf("try %d %d: %s: %s; %s; %s\n", s, o, ex.err, show(a), show(b), show(c));
    }
}

# the local holds a reference: the value is the one of the referenced lvalue, whose type is kept
sub test_ref(int s, int o) {
    auto v = operand(s);
    auto a = \v;
    printf("ref auto %d %d: %s = %s\n", s, o, show(a += operand(o)), show(v));
    any b = \v;
    printf("ref any %d %d: %s = %s\n", s, o, show(b += operand(o)), show(v));
    auto! c = \v;
    printf("ref auto! %d %d: %s = %s\n", s, o, show(c += operand(o)), show(v));
}

auto sub give(auto o) {
    any x;
    return x += o;
}

auto sub give_last(auto o, int n) {
    any x;
    for (int i = 0; i < n; ++i) {
        if (i == n - 1) {
            return x += o;
        }
        x += o;
    }
    return x;
}

# the value of the operation holds the container, too, so the next operation changes a copy
sub test_loop() {
    auto x;
    any y;
    list<auto> l();
    for (int i = 0; i < 4; ++i) {
        l += (x += (i,)).size();
        list<int> typed = (i,);
        auto held = (y += typed);
        y += 9;
        l += held.size();
    }
    printf("loop: %y %y %y\n", l, x, y);
}

# a weak reference to the container of the local follows each change
sub test_weak() {
    any x = (1,);
    auto w := x;
    for (int i = 0; i < 3; ++i) {
        printf("weak: %y", (x += i));
        printf(" %y %y\n", x, w);
    }
    # the operand is the container of another variable, which a weak reference designates
    list<int> src = (5, 6);
    auto w2 := src;
    any z;
    auto r = (z += src);
    z += 7;
    src += 8;
    printf("weak operand: %s %s %s %y\n", show(r), show(z), show(src), w2);
}

# a destructor changes the local after the operation: the value is the one that the operation stored
sub test_destructor() {
    any x = {"a": new Marker("m"), "b": 1};
    auto r = (x += {"a": 2});
    printf("destructor: %y %y\n", r, x);
    auto y = 1;
    code c = sub () { y = "changed"; };
    y += 1;
    c();
    printf("closure: %y\n", y);
    # an object is changed in place
    any o = new Marker("o");
    auto p = (o += {"name": "p"});
    printf("object: %y %y %y\n", o.name, p.name, p == o);
}

# the operations are not in a try block of their function
sub run(string name, code f, int s, int o) {
    try {
        f(s, o);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s %d %d: %s: %s\n", name, s, o, ex.err, ex.desc);
    }
}

for (int s = 0; s < Operands; ++s) {
    for (int o = 0; o < Operands; ++o) {
        run("auto", \test_auto(), s, o);
        run("any", \test_any(), s, o);
        run("auto!", \test_auto_nn(), s, o);
        run("try", \test_try(), s, o);
        run("ref", \test_ref(), s, o);
    }
}

for (int o = 0; o < Operands; ++o) {
    printf("give %d: %s %s\n", o, show(give(operand(o))), show(give_last(operand(o), 3)));
}

for (int i = 0; i < 2; ++i) {
    test_loop();
    test_weak();
    test_destructor();
}

# top-level locals, which native code reads from the runtime stack
for (int o = 0; o < Operands; ++o) {
    auto a;
    any b;
    auto! c;
    auto ra = (a += operand(o));
    auto rb = (b += operand(o));
    auto rc = (c += operand(o));
    printf("top-level %d: %s = %s; %s = %s; %s = %s\n", o, show(ra), show(a), show(rb), show(b), show(rc), show(c));
}

# an operand that nothing else holds is moved to the local, and the weak reference follows it
auto t1;
auto t2 = (t1 += weak_list());
t1[0] = 9;
printf("top-level temporary: %y %y %y\n", weak, t1, t2);
any t3 = NULL;
auto t4 = (t3 += weak_list());
t3[0] = 9;
printf("top-level temporary, any: %y %y %y\n", weak, t3, t4);
list<int> tsrc = (1, 2);
auto tw := tsrc;
any t5;
auto t6 = (t5 += tsrc);
t5 += 3;
tsrc += 4;
printf("top-level variable: %y %s %s %s\n", tw, show(t5), show(t6), show(tsrc));
