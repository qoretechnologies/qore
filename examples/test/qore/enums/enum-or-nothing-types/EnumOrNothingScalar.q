# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of enum-or-nothing-types.qtest: a value of the or-nothing type of an enum converts to a scalar as the base
# type of the enum does, so the operators that take a number, a string or an index take it with no warning

%modern
%enable-all-warnings
%requires reflection

enum Off : int { One = 1, Two = 2 }
enum Word : string { Ab = "Ab" }

*Off sub off(bool v) {
    return v ? Off::One : NOTHING;
}

*int sub num(bool v) {
    return v ? 1 : NOTHING;
}

*Word sub word(bool v) {
    return v ? Word::Ab : NOTHING;
}

*string sub txt(bool v) {
    return v ? "a" : NOTHING;
}

#! returns the value of the call, or the code of the exception that it raised
string sub res(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

const Values = (10, 20, 30);
const Keys = {"1": "k"};

#! the operators with a value of the or-nothing type of an enum
sub enum_rows(bool v) {
    *Off x = off(v);
    list<int> l = Values;
    hash<auto> h = Keys;
    printf("1 %s\n", res(auto sub () { return x .. 3; }));
    printf("2 %s\n", res(auto sub () { return 0 .. x; }));
    printf("3 %s\n", res(auto sub () { return l[x..2]; }));
    printf("4 %s\n", res(auto sub () { return l[0..x]; }));
    printf("5 %s\n", res(auto sub () { return l[0,x]; }));
    printf("6 %s\n", res(auto sub () { return l[x]; }));
    printf("7 %s\n", res(auto sub () { return x | 4; }));
    printf("8 %s\n", res(auto sub () { return 4 | x; }));
    printf("9 %s\n", res(auto sub () { return x ^ 3; }));
    printf("10 %s\n", res(auto sub () { return 3 ^ x; }));
    int i = 5;
    i += x;
    printf("12 %y\n", i);
    printf("13 %y\n", 5 + x);
    printf("14 %y\n", h{x});
}

#! the same operators with a value of the or-nothing type of the enum's base type
sub int_rows(bool v) {
    *int x = num(v);
    list<int> l = Values;
    hash<auto> h = Keys;
    printf("1 %s\n", res(auto sub () { return x .. 3; }));
    printf("2 %s\n", res(auto sub () { return 0 .. x; }));
    printf("3 %s\n", res(auto sub () { return l[x..2]; }));
    printf("4 %s\n", res(auto sub () { return l[0..x]; }));
    printf("5 %s\n", res(auto sub () { return l[0,x]; }));
    printf("6 %s\n", res(auto sub () { return l[x]; }));
    printf("7 %s\n", res(auto sub () { return x | 4; }));
    printf("8 %s\n", res(auto sub () { return 4 | x; }));
    printf("9 %s\n", res(auto sub () { return x ^ 3; }));
    printf("10 %s\n", res(auto sub () { return 3 ^ x; }));
    int i = 5;
    i += x;
    printf("12 %y\n", i);
    printf("13 %y\n", 5 + x);
    printf("14 %y\n", h{x});
}

sub word_row(bool v) {
    string s = "a";
    s += word(v);
    printf("11 %y\n", s);
}

sub main() {
    foreach bool v in ((True, False)) {
        printf("*Off, %s\n", v ? "a value" : "NOTHING");
        enum_rows(v);
        printf("*int, %s\n", v ? "a value" : "NOTHING");
        int_rows(v);
        word_row(v);
    }
    foreach string name in (("off", "word", "num", "txt")) {
        printf("15 %s: %y\n", name, Function::forName(name).getVariants()[0].getReturnType().canConvertToScalar());
    }
}

main();
