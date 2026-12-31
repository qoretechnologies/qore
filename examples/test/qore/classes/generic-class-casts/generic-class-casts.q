# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of generic-class-casts.qtest: a cast to a generic class accepts the objects that an assignment to a variable
# of the type accepts

%modern

class Box<T> {
    public { T v; }
    constructor(T n) { v = n; }
    T get() { return v; }
}

class IntBox inherits Box<int> {
    constructor(int n) : Box(n) {}
}

#! a generic class whose parent has its type parameter as the type argument
class SubBox<U> inherits Box<U> {
    constructor(U n) : Box(n) {}
}

class Hidden inherits private Box<int> {
    constructor(int n) : Box(n) {}
    auto inClass() { return cast<Box<int>>(self).get(); }
    auto inClassOther() { return cast<Box<string>>(self).get(); }
}

class Other {
}

#! casts with the type parameter of the class and of a method
class Caster<T> {
    auto value(auto v) { return cast<Box<T>>(v).get(); }
    auto valueU<U>(auto v) { return cast<Box<U>>(v).get(); }
    static auto valueStatic<U>(auto v) { return cast<*Box<U>>(v).get(); }
    static auto valueOfClass(auto v) { return cast<Box<T>>(v).get(); }
}

#! gives a value whose type the parser does not know
auto sub same(auto v) {
    return v;
}

auto sub to_value<T>(auto v) {
    return cast<Box<T>>(v).get();
}

int sub take(Box<int> b) {
    return b.get();
}

sub put(Queue<auto> q, Box<int> b) {
    q.push(b.get());
}

#! the cast and the handler of its exception in one function
string sub direct(auto v) {
    try {
        return sprintf("%y", cast<Box<int>>(v).get());
    } catch (hash<ExceptionInfo> ex) {
        return "refused with " + ex.err;
    }
}

#! the value of the call, or the code of the exception that it raised
string sub result(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

sub show(string label, code c) {
    printf("%s: %s\n", label, result(c));
}

sub concrete() {
    auto i = same(new Box<int>(5));
    auto s = same(new Box<string>("a"));
    show("the same type argument", auto sub () { return cast<Box<int>>(i).get(); });
    show("another type argument", auto sub () { return cast<Box<int>>(s).get(); });
    show("a float for an int", auto sub () { return cast<Box<int>>(same(new Box<float>(2.5))).get() / 2; });
    show("a declared variable", auto sub () { Box<string> b("a"); return cast<Box<int>>(b).get(); });
    show("a subclass", auto sub () { return cast<Box<int>>(same(new IntBox(7))).get(); });
    show("a subclass, another type argument", auto sub () { return cast<Box<string>>(same(new IntBox(7))).get(); });
    show("a generic subclass", auto sub () { return cast<Box<int>>(same(new SubBox<int>(8))).get(); });
    show("a generic subclass, another type argument", auto sub () {
        return cast<Box<int>>(same(new SubBox<string>("b"))).get();
    });
    show("to the subclass", auto sub () { return cast<IntBox>(same(new IntBox(7))).get(); });
    show("a list as type argument", auto sub () {
        return cast<Box<list<int>>>(same(new Box<list<int>>((1, 2)))).get();
    });
    show("another list as type argument", auto sub () {
        return cast<Box<list<string>>>(same(new Box<list<int>>((1, 2)))).get();
    });
    show("a box in a box", auto sub () {
        return cast<Box<Box<int>>>(same(new Box<Box<int>>(new Box<int>(3)))).get().get();
    });
    show("another box in a box", auto sub () {
        return cast<Box<Box<string>>>(same(new Box<Box<int>>(new Box<int>(3)))).get().get();
    });
    show("an argument", auto sub () { return take(cast<Box<int>>(i)); });
    show("an argument, another type argument", auto sub () { return take(cast<Box<int>>(s)); });
    show("an assignment", auto sub () { Box<int> b = cast<Box<int>>(s); return b.get(); });
    show("object", auto sub () { return cast<object>(s) instanceof Box<string> ? 1 : 0; });
}

sub wildcards() {
    auto i = same(new Box<int>(5));
    auto s = same(new Box<string>("a"));
    show("any type argument", auto sub () { return cast<Box<?>>(s).get(); });
    show("an upper bound", auto sub () { return cast<Box<? extends int>>(i).get(); });
    show("an upper bound, another type argument", auto sub () { return cast<Box<? extends int>>(s).get(); });
}

sub orNothing() {
    auto i = same(new Box<int>(5));
    auto s = same(new Box<string>("a"));
    show("or nothing, no value", auto sub () { return cast<*Box<int>>(same(NOTHING)); });
    show("or nothing, the same type argument", auto sub () { return cast<*Box<int>>(i).get(); });
    show("or nothing, another type argument", auto sub () { return cast<*Box<int>>(s).get(); });
}

#! errors that a cast to a class without type arguments raises as well
sub classErrors() {
    show("no value", auto sub () { return cast<Box<int>>(same(NOTHING)).get(); });
    show("no object", auto sub () { return cast<Box<int>>(same(1)).get(); });
    show("another class", auto sub () { return cast<Box<int>>(same(new Other())).get(); });
    show("a private parent", auto sub () { return cast<Box<int>>(same(new Hidden(9))).get(); });
    show("a private parent in the class", auto sub () { return (new Hidden(9)).inClass(); });
    show("a private parent in the class, another type argument", auto sub () {
        return (new Hidden(9)).inClassOther();
    });
}

sub typeParameters() {
    auto i = same(new Box<int>(5));
    auto s = same(new Box<string>("a"));
    show("a function's type parameter", auto sub () { return to_value<int>(i); });
    show("a function's type parameter, another type argument", auto sub () { return to_value<int>(s); });
    show("the same function with another type", auto sub () { return to_value<string>(s); });
    show("the class's type parameter", auto sub () { Caster<int> c(); return c.value(i); });
    show("the class's type parameter, another type argument", auto sub () { Caster<int> c(); return c.value(s); });
    show("a method's type parameter", auto sub () { Caster<int> c(); return c.valueU<string>(s); });
    show("a method's type parameter, another type argument", auto sub () {
        Caster<int> c();
        return c.valueU<string>(i);
    });
    show("a static method's type parameter", auto sub () { return Caster<int>::valueStatic<string>(s); });
    show("a static method's type parameter, another type argument", auto sub () {
        return Caster<int>::valueStatic<string>(i);
    });
}

#! one cast in a method of a generic class that runs for different type arguments of the class in turn
sub typeArgumentsInTurn() {
    auto i = same(new Box<int>(5));
    auto s = same(new Box<string>("a"));
    Caster<int> ci();
    Caster<string> cs();
    show("in turn, int", auto sub () { return ci.value(i); });
    show("in turn, string", auto sub () { return cs.value(s); });
    show("in turn, int, another type argument", auto sub () { return ci.value(s); });
    show("in turn, string, another type argument", auto sub () { return cs.value(i); });
    show("in turn, int again", auto sub () { return ci.value(i); });
    show("static in turn, int", auto sub () { return Caster<int>::valueOfClass(i); });
    show("static in turn, string", auto sub () { return Caster<string>::valueOfClass(s); });
    show("static in turn, int, another type argument", auto sub () { return Caster<int>::valueOfClass(s); });
    show("static in turn, string, another type argument", auto sub () {
        return Caster<string>::valueOfClass(i);
    });
    show("static in turn, int again", auto sub () { return Caster<int>::valueOfClass(i); });
}

sub builtinClasses() {
    auto i = same(new Queue<int>());
    auto raw = same(new Queue());
    show("a queue", auto sub () { return cast<Queue<int>>(i).size(); });
    show("a queue, another type argument", auto sub () { return cast<Queue<string>>(i).size(); });
    show("a queue without type arguments", auto sub () { return cast<Queue<auto>>(raw).size(); });
    show("a queue without type arguments to another one", auto sub () { return cast<Queue<int>>(raw).size(); });
    show("to a queue without type arguments", auto sub () { return cast<Queue>(i).size(); });
}

#! one cast that gets objects of different types in turn
sub oneCast() {
    list<auto> values = (new Box<int>(1), new Box<string>("a"), new IntBox(2), new Other(), new Box<int>(3));
    for (int i = 0; i < 5; ++i) {
        printf("value %d: %s\n", i, direct(values[i]));
    }
}

sub inBackground() {
    auto i = same(new Box<int>(5));
    Queue<auto> q();
    background put(q, cast<Box<int>>(i));
    printf("in another thread: %y\n", q.get(60s));
}

#! a deleted object is not refused, as by a cast to a class without type arguments
sub deletedObject() {
    auto b = same(new Box<int>(5));
    auto other = b;
    delete b;
    show("a deleted object", auto sub () { auto x = cast<Box<int>>(other); return 1; });
}

sub main() {
    concrete();
    wildcards();
    orNothing();
    classErrors();
    typeParameters();
    typeArgumentsInTurn();
    builtinClasses();
    oneCast();
    inBackground();
    deletedObject();
}

main();
