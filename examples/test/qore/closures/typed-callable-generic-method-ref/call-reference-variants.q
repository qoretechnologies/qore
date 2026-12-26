# Copyright 2026 Qore Technologies, s.r.o.
# qore#10210: a call reference to an overloaded function or method is accepted for a typed callable type if a call
# through the type can select a variant that fits it.
%modern

# the value that a call through the reference returns, or the error of an assignment that is refused
string sub result(code assign_and_call) {
    try {
        return sprintf("%y", assign_and_call());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# --- two variants of a class: one that fits is enough, also if a call prefers the other one
class Two {
    int m(auto x) { return 1; }
    string m(string x) { return "s"; }
}

class TwoReversed {
    string m(string x) { return "s"; }
    int m(auto x) { return 1; }
}

Two b();
TwoReversed br();
printf("two variants: %s %s %s %s\n", result(auto sub () { code<int(string)> c = \b.m(); return c("a"); }),
    result(auto sub () { code<string(string)> c = \b.m(); return c("a"); }),
    result(auto sub () { code<int(int)> c = \b.m(); return c(1); }),
    result(auto sub () { code<string(int)> c = \b.m(); return c(1); }));
printf("two variants, reversed: %s %s %s %s\n", result(auto sub () { code<int(string)> c = \br.m(); return c("a"); }),
    result(auto sub () { code<string(string)> c = \br.m(); return c("a"); }),
    result(auto sub () { code<int(int)> c = \br.m(); return c(1); }),
    result(auto sub () { code<string(int)> c = \br.m(); return c(1); }));
# a type whose argument can have any value: both variants can be called
printf("any value: %s\n", result(auto sub () { code<int(auto)> c = \b.m(); return c(1); }));

# --- a variant of a class that takes only some of the values does not hide those of the parent class
class Base {
    int m(int x) { return x; }
}

class Derived inherits Base {
    string m(string x) { return x; }
}

class AnyBase {
    auto m(int x) { return x; }
    auto pair(int x, int y) { return x; }
}

# m() takes every integer; the types of the two values of pair() can contradict each other, and the call goes on then
class AnyDerived inherits AnyBase {
    string m(int x) { return "derived"; }
    string pair<U>(U x, U y) { return "derived"; }
}

Derived derived();
AnyDerived any_derived();
printf("parent class: %s %s %s %s %s\n", result(auto sub () { code<int(auto)> c = \derived.m(); return c(3); }),
    result(auto sub () { code<int(*int)> c = \derived.m(); return c(3); }),
    result(auto sub () { code<int(int)> c = \any_derived.m(); return "accepted"; }),
    result(auto sub () { code<int(int, int)> c = \any_derived.pair(); return "accepted"; }),
    result(auto sub () { code<string(int, int)> c = \any_derived.pair(); return c(1, 2); }));

# an integer given as a float selects another variant than a float does
class Soft {
    string m(float x) { return "float"; }
    int m(softint x) { return x; }
}

Soft soft();
printf("integer for a float: %s %s\n", result(auto sub () { code<int(float)> c = \soft.m(); return c(3); }),
    result(auto sub () { code<string(float)> c = \soft.m(); return c(3.5); }));

# --- the class context that the reference was made in counts, not that of the code that assigns or calls it
class Access {
    public int m(int x) { return x; }
    private string m(string x) { return "private " + x; }
    private:internal bool m(bool x) { return !x; }

    code ref() { return \m(); }
    code selfRef() { return \self.m(); }

    # the assignment is made here for a reference that was made outside
    string take(code c) {
        return result(auto sub () { code<string(string)> t = c; return t("a"); });
    }
}

class AccessChild inherits Access {
    code childRef() { return \m(); }
}

Access a();
AccessChild ac();
printf("outside: %s %s %s\n", result(auto sub () { code<int(int)> c = \a.m(); return c(3); }),
    result(auto sub () { code<string(string)> c = \a.m(); return c("a"); }),
    result(auto sub () { code<bool(bool)> c = \a.m(); return c(True); }));
printf("inside: %s %s %s\n", result(auto sub () { code<int(int)> c = a.ref(); return c(3); }),
    result(auto sub () { code<string(string)> c = a.ref(); return c("a"); }),
    result(auto sub () { code<bool(bool)> c = a.selfRef(); return c(True); }));
printf("made outside, assigned inside: %s\n", a.take(\a.m()));
printf("child: %s %s\n", result(auto sub () { code<string(string)> c = ac.childRef(); return c("a"); }),
    result(auto sub () { code<bool(bool)> c = ac.childRef(); return c(True); }));

# --- a parent class that is inherited privately
class Hidden {
    string m(string x) { return "hidden " + x; }
}

class Shown {
    int m(int x) { return x + 1; }
}

class Mixed inherits private Hidden, public Shown {
    bool m(bool x) { return x; }
    code ref() { return \m(); }
}

Mixed mx();
printf("private parent: %s %s %s\n", result(auto sub () { code<string(string)> c = \mx.m(); return c("a"); }),
    result(auto sub () { code<int(int)> c = \mx.m(); return c(1); }),
    result(auto sub () { code<string(string)> c = mx.ref(); return c("a"); }));

# --- extra arguments: only a variant that reads them takes them
int sub plain(int x) { return x; }
int sub with_argv(int x) { return x + elements argv; }
int sub with_dots(int x, ...) { return x + elements argv; }
printf("extra arguments: %s %s %s\n", result(auto sub () { code<int(int, int)> c = \plain(); return c(1, 2); }),
    result(auto sub () { code<int(int, int)> c = \with_argv(); return c(1, 2); }),
    result(auto sub () { code<int(int, int)> c = \with_dots(); return c(1, 2); }));

# --- the type parameters of the method itself, and the type arguments given with a function
class Gen<T> {
    U id<U>(U x) { return x; }
    hash<string, T> pair<U>(T x, U y) { return {"a": x}; }
}

class GenChild<T> inherits Gen<T> {
    U id<U>(U x) { return x; }
}

U sub same<U>(U x) { return x; }

Gen<int> g();
GenChild<int> gc();
printf("inferred: %s %s %s %s\n", result(auto sub () { code<int(int)> c = \g.id(); return c(5); }),
    result(auto sub () { code<string(int)> c = \g.id(); return c(5); }),
    result(auto sub () { code<string(string)> c = \gc.id(); return c("a"); }),
    result(auto sub () { code<int(string)> c = \gc.id(); return c("a"); }));
printf("explicit: %s %s\n", result(auto sub () { code<string(string)> c = \same<string>(); return c("a"); }),
    result(auto sub () { code<int(int)> c = \same<string>(); return c(5); }));
printf("both: %s %s\n", result(auto sub () { code<hash<string, int>(int, string)> c = \g.pair(); return c(5, "a").a; }),
    result(auto sub () { code<hash<string, string>(string, string)> c = \g.pair(); return c("a", "a").a; }));

# --- a type parameter that a call binds with the value it gives: the default type of the type parameter, or a declared
# type that accepts values of other types, does not decide
class Parent { }
class Child inherits Parent { }
class Box<T> { public { T value; } constructor(T x) { value = x; } }

U sub with_default<U = string>(U x) { return x; }
U sub from_list<U = string>(list<U> l) { return l[0]; }
U sub from_hash<U = string>(hash<string, U> h) { return h.firstValue(); }
U sub second<T, U = string>(T x, U y) { return y; }
U sub not_given<T, U = string>(T x) { return "s"; }
U sub make<U = string>() { return "s"; }
Box<U> sub box<U>(U x) { return new Box<U>(x); }
Box<U> sub box_optional<U = string>(U x, *U y) { return new Box<U>(x); }
Box<U> sub box_default<U = string>() { return new Box<U>("s"); }
union<Box<U>, string> sub box_union<U>(U x) { return new Box<U>(x); }
U sub same_bound<U: Parent>(U x) { return x; }

list<int> ints = (5,);
hash<string, int> int_hash = {"a": 5};
Child child();
printf("default type, any value: %s %s %s\n",
    result(auto sub () { code<int(auto)> c = \with_default(); return c(5); }),
    result(auto sub () { code<int(list)> c = \from_list(); return c(ints); }),
    result(auto sub () { code<int(hash<auto>)> c = \from_hash(); return c(int_hash); }));
printf("default type, explicit: %s %s %s %s\n",
    result(auto sub () { code<int(...)> c = \second<string>(); return c("a", 5); }),
    result(auto sub () { code<int(string, auto)> c = \second<string>(); return c("a", 5); }),
    result(auto sub () { code<int(string, int)> c = \second<string>(); return c("a", 5); }),
    result(auto sub () { code<int(int, int)> c = \second<string>(); return c(1, 5); }));
printf("default type, no argument binds it: %s %s %s %s\n",
    result(auto sub () { code<string()> c = \make(); return c(); }),
    result(auto sub () { code<int()> c = \make(); return c(); }),
    result(auto sub () { code<string(int)> c = \not_given(); return c(1); }),
    result(auto sub () { code<int(int)> c = \not_given(); return c(1); }));
# the type arguments of a class must be the same, and a value can have another type than the declared one (an enum value
# given for an integer): only a type argument that is the same in every call is accepted
printf("class type, certain: %s %s %s %s %s\n",
    result(auto sub () { code<Box<int>(int)> c = \box<int>(); return c(5).value; }),
    result(auto sub () { code<Box<int>(int, ...)> c = \box<int>(); return c(5).value; }),
    result(auto sub () { code<Box<Parent>(Parent)> c = \box<Parent>(); return c(child).value.className(); }),
    result(auto sub () { code<Box<?>(Parent)> c = \box(); return c(child).value.className(); }),
    result(auto sub () { code<Box<string>()> c = \box_default(); return c().value; }));
printf("class type, refused: %s %s %s %s %s %s %s\n",
    result(auto sub () { code<Box<int>(int)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<int>(int, ...)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<string>(int)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<Parent>(Parent)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<Child>(Parent)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<int>(*int)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<auto>(auto)> c = \box(); return "accepted"; }));
printf("class type, more forms refused: %s %s %s\n",
    result(auto sub () { code<Box<int>(...)> c = \box(); return "accepted"; }),
    result(auto sub () { code<Box<string>(int)> c = \box_optional(); return "accepted"; }),
    result(auto sub () { code<Box<int>()> c = \box_default(); return "accepted"; }));
printf("class type in a union: %s %s\n",
    result(auto sub () { code<Box<int>(int)> c = \box_union(); return "accepted"; }),
    result(auto sub () { code<union<Box<int>, string>(int)> c = \box_union<int>(); return c(5).value; }));
printf("bound: %s %s\n",
    result(auto sub () { code<Child(Parent)> c = \same_bound(); return c(child).className(); }),
    result(auto sub () { code<int(Parent)> c = \same_bound(); return c(child); }));

# --- builtin variants: the one that does nothing without arguments cannot be called with strict arguments
printf("builtin: %s %s\n", result(auto sub () { code<binary(string)> c = \gzip(); return c("a").typeCode() == NT_BINARY; }),
    result(auto sub () { code<nothing()> c = \gzip(); c(); return "called"; }));
