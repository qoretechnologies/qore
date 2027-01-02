#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# map, map with select and the hash forms over a list with a declared element type, whose expression is the call of a
# typed code reference (qore#9916): the code has no declared return type and gives a value of another type, which is
# stored as it is and decides the type of the result: it is neither converted to the declared return type ("converted")
# nor refused ("refused").  Each row stands beside its twin ("... twin"), the same code with the type code, except for
# the objects.  See ../declared-auto-types.qtest

%modern

our string Trace;

class Traced {
    private {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        Trace += sprintf(" ~%d", n);
    }
}

# a value of a type that the parser does not know
auto sub any(auto v) {
    return v;
}

# the type of a list and of its first element
string sub show_list(auto v) {
    return sprintf("%s:%s ", v.fullType(), v[0].type());
}

# the type of a hash and of its first value
string sub show_hash(auto v) {
    return sprintf("%s:%s ", v.fullType(), v.k0.type());
}

string sub converted() {
    list<int> l = (1, 2);
    code<float(int)> c = auto sub (int i) { return any(3); };
    return show_list((map c($1), l))
        + show_list((map c($1), l, $1 > 0))
        + show_hash((map {"k" + $#: c($1)}, l))
        + show_hash((map {"k" + $#: c($1)}, l, $1 > 0));
}

string sub converted_twin() {
    list<int> l = (1, 2);
    code c = auto sub (int i) { return any(3); };
    return show_list((map c($1), l))
        + show_list((map c($1), l, $1 > 0))
        + show_hash((map {"k" + $#: c($1)}, l))
        + show_hash((map {"k" + $#: c($1)}, l, $1 > 0));
}

string sub refused(int form) {
    list<int> l = (1, 2);
    code<int(int)> c = auto sub (int i) { return any("a"); };
    try {
        switch (form) {
            case 0: return show_list((map c($1), l));
            case 1: return show_list((map c($1), l, $1 > 0));
            case 2: return show_hash((map {"k" + $#: c($1)}, l));
            case 3: return show_hash((map {"k" + $#: c($1)}, l, $1 > 0));
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " ";
    }
    return "no form ";
}

string sub refused_all() {
    return refused(0) + refused(1) + refused(2) + refused(3);
}

string sub refused_twin(int form) {
    list<int> l = (1, 2);
    code c = auto sub (int i) { return any("a"); };
    try {
        switch (form) {
            case 0: return show_list((map c($1), l));
            case 1: return show_list((map c($1), l, $1 > 0));
            case 2: return show_hash((map {"k" + $#: c($1)}, l));
            case 3: return show_hash((map {"k" + $#: c($1)}, l, $1 > 0));
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " ";
    }
    return "no form ";
}

string sub refused_twin_all() {
    return refused_twin(0) + refused_twin(1) + refused_twin(2) + refused_twin(3);
}

# the values are objects: the place of their destructors in the trace
string sub refused_object(int form) {
    list<int> l = (1, 2);
    code<int(int)> c = auto sub (int i) { return any(new Traced(i)); };
    Trace = "";
    try {
        switch (form) {
            case 0: {
                auto! r = map c($1), l;
                Trace += " stored" + r.size();
                break;
            }
            case 1: {
                auto! r = map c($1), l, $1 > 0;
                Trace += " stored" + r.size();
                break;
            }
            case 2: {
                auto! r = map {"k" + $#: c($1)}, l;
                Trace += " stored" + r.size();
                break;
            }
            case 3: {
                auto! r = map {"k" + $#: c($1)}, l, $1 > 0;
                Trace += " stored" + r.size();
                break;
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        Trace += " " + ex.err;
    }
    return Trace + " end";
}

# runs a row three times: with QORE_IR_THRESHOLD=1 and QORE_JIT_THRESHOLD=1, its later calls run as native code in the
# jit mode
sub row(string label, code c) {
    string first = c();
    for (int i = 1; i < 3; ++i) {
        string again = c();
        if (again != first) {
            printf("%s: CALL %d DIFFERS: %s\n", label, i + 1, trim(again));
        }
    }
    printf("%s: %s\n", label, trim(first));
}

row("typed code in map, converted", \converted());
row("typed code in map, converted, twin", \converted_twin());
row("typed code in map, refused", \refused_all());
row("typed code in map, refused, twin", \refused_twin_all());
row("typed code in map, refused object, map", string sub () { return refused_object(0); });
row("typed code in map, refused object, map with select", string sub () { return refused_object(1); });
row("typed code in map, refused object, hash map", string sub () { return refused_object(2); });
row("typed code in map, refused object, hash map with select", string sub () { return refused_object(3); });
