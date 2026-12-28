#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# references to generic methods whose type parameters have a bound or a default type that nothing else in the class
# names

%modern
%no-child-restrictions

# returns whether a variable of each type takes the callable
bool sub takes_nothing(auto c) {
    try {
        code<nothing(int)> v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}
bool sub takes_string(auto c) {
    try {
        code<string(int)> v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}

Program sub get_program(string src) {
    Program p(PO_NEW_STYLE);
    p.parse(src, "source");
    return p;
}

const Src = "
class B1 { public { int i = 1; } }
class B2 { public { int i = 1; } }
hashdecl H3 { int i = 1; }
enum E4 { One = 1 }
class K {
    public { int x = 1; }
    *T bound_class<T: B1>(int i) { return; }
    *T default_class<T = B2>(int i) { return; }
    *T bound_hash<T: hash<H3>>(int i) { return; }
    T default_enum<T = E4>(int i) { throw 'NOT-CALLED'; }
}
auto sub get_object() { return new K(); }
";

list<auto> sub get_references(object o) {
    return (\o.bound_class(), \o.default_class(), \o.bound_hash(), \o.default_enum());
}

const Names = ("bound class", "default class", "bound hash", "default enum");

# the Program exists
Program p = get_program(Src);
object o = p.callFunction("get_object");
list<auto> refs = get_references(o);
foreach auto c in (refs) {
    printf("%s, Program exists: %y %y\n", Names[$#], takes_nothing(c), takes_string(c));
}
delete p;
# the same references: the types of the signatures have been asked for
foreach auto c in (refs) {
    printf("%s, type known: %y %y\n", Names[$#], takes_nothing(c), takes_string(c));
}

# the types are asked for after the deletion only
p = get_program(Src);
o = p.callFunction("get_object");
delete p;
list<auto> later_refs = get_references(o);
foreach auto c in (later_refs) {
    printf("%s, type not known: %y %y\n", Names[$#], takes_nothing(c), takes_string(c));
}
printf("object: %d\n", o.x);
