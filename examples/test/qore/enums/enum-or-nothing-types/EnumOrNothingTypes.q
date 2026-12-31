# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of enum-or-nothing-types.qtest: the or-nothing type of an enum given by a typedef, a type parameter or a fold

%modern
%requires reflection
%requires EnumOrNothingTypesMod

enum Color : int { Red = 1, Green = 2 }
enum Shade : int { Dark = 1, Light = 2 }
enum Name : string { Ab = "Ab", Cd = "Cd" }

typedef ColorAlias = Color;
typedef ColorAlias2 = ColorAlias;
typedef MaybeColor = *Color;
typedef IntAlias = int;

class Members {
    public {
        *Color written;
        *ColorAlias alias;
    }
}

hashdecl HMembers {
    *Color written;
    *ColorAlias alias;
}

hashdecl HColor {
    Color c = Color::Green;
}

class Plain {
}

#! gives a value whose type the parser does not know
auto sub same(auto v) {
    return v;
}

#! the value and its type, or the error, that the code gives
string sub result(code c) {
    try {
        auto v = c();
        return sprintf("%y %s", v, v.fullType());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! prints what two spellings of a type give for one value: once if they give the same
sub both(string label, string first, string second) {
    printf("%s: %s\n", label, first == second ? first : sprintf("%s, but %s", first, second));
}

auto sub paramWritten(*Color c) { return c; }
auto sub paramAlias(*ColorAlias c) { return c; }
*Color sub returnWritten(auto v) { return v; }
*ColorAlias sub returnAlias(auto v) { return v; }

*T sub maybe<T>(auto v) { return v; }
*T sub absent<T>(int i) { return NOTHING; }

int sub takesInt(int i) { return i; }
auto sub takesColor(Color c) { return c; }
auto sub takesShade(Shade s) { return s; }

sub typedefs() {
    list<auto> values = (Color::Red, 2, "x", Shade::Dark);
    list<string> labels = ("the enum", "int", "string", "another enum");
    for (int i = 0; i < 4; ++i) {
        auto value = values[i];
        string label = labels[i];
        both("variable " + label, result(auto sub () { *Color c = value; return c; }),
            result(auto sub () { *ColorAlias c = value; return c; }));
        both("alias of an alias " + label, result(auto sub () { *Color c = value; return c; }),
            result(auto sub () { *ColorAlias2 c = value; return c; }));
        both("or-nothing alias " + label, result(auto sub () { MaybeColor c = value; return c; }),
            result(auto sub () { *MaybeColor c = value; return c; }));
        both("parameter " + label, result(auto sub () { return paramWritten(value); }),
            result(auto sub () { return paramAlias(value); }));
        both("return value " + label, result(auto sub () { return returnWritten(value); }),
            result(auto sub () { return returnAlias(value); }));
        both("member " + label, result(auto sub () { Members m(); m.written = value; return m.written; }),
            result(auto sub () { Members m(); m.alias = value; return m.alias; }));
        both("hashdecl member " + label,
            result(auto sub () { hash<HMembers> h(); h.written = value; return h.written; }),
            result(auto sub () { hash<HMembers> h(); h.alias = value; return h.alias; }));
        both("union " + label, result(auto sub () { *union<Color> c = value; return c; }),
            result(auto sub () { *Color c = value; return c; }));
    }
    printf("no value: %s\n", result(auto sub () { *ColorAlias c = same(NOTHING); return c; }));
    printf("NULL: %s\n", result(auto sub () { *ColorAlias c = same(NULL); return c; }));
}

sub typeParameters() {
    printf("*T: %s\n", result(auto sub () { return maybe<Color>(Color::Green); }));
    printf("*T no value: %s\n", result(auto sub () { return maybe<Color>(NOTHING); }));
    printf("*T another type: %s\n", result(auto sub () { return maybe<Color>("x"); }));

    # the callable is only assigned: a refused one is never called
    printf("callable accepted: %s\n", result(auto sub () {
        auto f = same(\absent<Color>());
        code<*Color(int)> c = f;
        return c(1);
    }));
    printf("callable refused: %s\n", result(auto sub () {
        auto f = same(\absent<Color>());
        code<string(int)> c = f;
        return exists c;
    }));
}

sub folds() {
    Color red = Color::Red;
    int one = 1;
    *Color none;
    auto v = (red, none);
    printf("list: %s\n", v.fullType());
    v = (none, red);
    printf("list, no value first: %s\n", v.fullType());
    v = (Color::Red, NOTHING);
    printf("list of constants: %s\n", v.fullType());
    v = (red, one);
    printf("list with a base type value: %s\n", v.fullType());
    v = (one, NOTHING);
    printf("list of int: %s\n", v.fullType());
    v = {"a": red, "b": NOTHING};
    printf("hash: %s\n", v.fullType());

    list<Color> l = (Color::Red, Color::Green);
    printf("element: %s\n", result(auto sub () { return l[0]; }));
    printf("element past the end: %s\n", result(auto sub () { return l[9]; }));
    v = l[0, 9];
    printf("slice: %s\n", v.fullType());
    printf("shift: %s\n", result(auto sub () { list<Color> l0 = l; return shift l0; }));
    printf("pop: %s\n", result(auto sub () { list<Color> l0 = l; return pop l0; }));

    # variables with an or-nothing type
    *Name a = Name::Ab;
    *Name b = Name::Cd;
    *Name c;
    auto h = {"a": a, "b": b};
    printf("hash of variables: %s\n", h.fullType());
    h = {"a": a, "b": c};
    printf("hash of variables, one without a value: %s\n", h.fullType());
}

sub reflectionTypes() {
    Type t = Enum::forName("Color").getType();
    printf("or nothing: %s\n", t.getOrNothingType().getName());
    printf("mandatory: %s\n", t.getOrNothingType().getMandatoryType().getName());
    printf("mandatory of a mandatory type: %s\n", t.getMandatoryType().getName());
}

#! values with an or-nothing enum type given to other types
sub conversions() {
    *Color green = Color::Green;
    *Color none;
    printf("int parameter: %y\n", takesInt(green));
    printf("enum parameter: %s\n", result(auto sub () { return takesColor(green); }));
    # an enum parameter refuses NOTHING as an int parameter does
    *int no_int;
    printf("enum parameter without a value: %y\n", result(auto sub () { return takesColor(none); })
        == result(auto sub () { return takesInt(no_int); }));
    printf("refused: %y\n", result(auto sub () { return takesColor(none); }) =~ /ERROR/);
    printf("parameter of another enum: %s\n", result(auto sub () { return takesShade(same(green)); }));
    printf("hashdecl member: %s\n", result(auto sub () {
        hash<HColor> h = <HColor>{"c": green};
        return h.c;
    }));
}

#! the calls are made by the function itself, so that native code can call the function directly
sub directCalls() {
    *Color green = Color::Green;
    *Color none;
    string rv = sprintf("%y", takesColor(green));
    try {
        rv += sprintf(" %y", takesColor(none));
    } catch (hash<ExceptionInfo> ex) {
        rv += " refused";
    }
    printf("direct calls: %s\n", rv);
}

string sub lower(*Name n, Name m) {
    string rv;
    if (n) {
        switch (n.lwr()) {
            case "ab": rv = "ab"; break;
            case "cd": rv = "cd"; break;
            default: rv = "other"; break;
        }
    }
    switch (m.upr()) {
        case "AB": rv += " AB"; break;
        case "CD": rv += " CD"; break;
        default: rv += " other"; break;
    }
    return rv;
}

#! searches in a string that is only made for the search
sub strings(string a, string b) {
    *Name cd = Name::Cd;
    *Name ab = Name::Ab;
    *Color two = Color::Green;
    printf("find: %d %d\n", (a + b).find(cd), (a + b).find(ab));
    printf("startsWith: %y %y\n", (a + b).startsWith(ab), (a + b).startsWith(cd));
    printf("substr: %s\n", (a + b).substr(two));
}

sub controls() {
    printf("typedef of int: %s\n", result(auto sub () { *IntAlias i = same(5); return i; }));
    printf("typedef of int, a string: %s\n", result(auto sub () { *IntAlias i = same("x"); return i; }));
    printf("*T of a class: %s\n", result(auto sub () { return maybe<Plain>(new Plain()).className(); }));
    printf("*T of a class, an int: %s\n", result(auto sub () { return maybe<Plain>(1); }));
}

sub moduleTypes() {
    *EnumOrNothingTypes::ModeAlias m = EnumOrNothingTypes::Mode::Write;
    printf("module: %s %s\n", EnumOrNothingTypes::mode_type(m), EnumOrNothingTypes::mode_type());
    printf("module, a string: %s\n", result(auto sub () {
        *EnumOrNothingTypes::ModeAlias m0 = same("w");
        return m0;
    }));
    printf("module function, a string: %y\n", result(auto sub () {
        return EnumOrNothingTypes::mode_type(same("w"));
    }) =~ /ERROR/);
}

sub main() {
    typedefs();
    typeParameters();
    folds();
    reflectionTypes();
    conversions();
    directCalls();
    printf("switch: %s\n", lower(Name::Ab, Name::Cd));
    strings("Ab", "Cd");
    controls();
    moduleTypes();
}

main();
