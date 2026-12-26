#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# constants with a declared type whose initializers are called when they are initialized; the environment variable
# CONV_CASE selects one that fails; run by aot-constant-conversion.qtest

%modern

class State {
    public {
        #! the calls of note() and items(); not initialized, as the constants are initialized in the same step
        static *int notes;
        static *int calls;
    }
}

int sub note() {
    ++State::notes;
    return 7;
}

int sub failing() {
    if (ENV.CONV_CASE == "member") {
        throw "MEMBER-FAILS", "the initializer of the member fails";
    }
    return 5;
}

hashdecl Item {
    int x = note();
    int y = 1;
}

hashdecl Failing {
    int x = failing();
    int y = 1;
}

list<hash<auto>> sub items(int y) {
    ++State::calls;
    return ({"y": y},);
}

auto sub nothing() {
}

# returns the second value if CONV_CASE is the name
auto sub value(string name, auto good, auto bad) {
    return ENV.CONV_CASE == name ? bad : good;
}

hash<auto> sub useB() {
    return {"b": ENV.CONV_CASE == "cycle" ? CycleB : 1};
}

hash<auto> sub useA() {
    return {"a": ENV.CONV_CASE == "cycle" ? CycleA : 2};
}

# uses the constant after it, which uses the one after that
const hash<string, list<hash<Item>>> OuterValue = {"second": MiddleValue, "own": items(1)};
const list<hash<Item>> MiddleValue = InnerValue + items(2);
const list<hash<Item>> InnerValue = items(3);
# a type that accepts no value, and one that converts the value
const *int Maybe = nothing();
const softlist<int> Soft = value("never", 4, NOTHING);

const list<hash<Failing>> Member = value("never", ({"y": 6},), NOTHING);
const int NoValue = value("no value", 8, NOTHING);
const list<int> WrongType = value("wrong type", (9,), ("a",));
const hash<auto> CycleA = useB();
const hash<auto> CycleB = useA();

sub show(string name, code get) {
    try {
        printf("%s: %y\n", name, get());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", name, ex.err);
    }
}

sub main() {
    show("first", auto sub () { return OuterValue; });
    show("second", auto sub () { return MiddleValue; });
    show("third", auto sub () { return InnerValue; });
    show("types", auto sub () { return (OuterValue.own[0].fullType(), MiddleValue.fullType()); });
    show("maybe", auto sub () { return Maybe; });
    show("soft", auto sub () { return Soft; });
    show("member", auto sub () { return Member; });
    show("no value", auto sub () { return NoValue; });
    show("wrong type", auto sub () { return WrongType; });
    show("cycle a", auto sub () { return CycleA; });
    show("cycle b", auto sub () { return CycleB; });
    # a second read gives the same result
    show("member again", auto sub () { return Member; });
    printf("calls: %d %d\n", State::calls, State::notes);
}

main();
