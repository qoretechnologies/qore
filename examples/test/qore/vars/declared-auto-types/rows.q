#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# variables of an auto type whose value gets another type than the parser saw last (qore#9916): in a loop, by a
# closure and by a called function.  Each row stands beside its twin ("... twin"), the same code with a type that the
# parser does not narrow (list<auto!>, hash<auto!>, auto!, code).  See ../declared-auto-types.qtest

%modern

our list<auto> GlobalList;
our list<auto!> GlobalListTwin;
our list<auto> GlobalListParsed;
our auto GlobalValue;
our auto! GlobalValueTwin;
our string Trace;
our string Notes;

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

    int zero() {
        return 0;
    }
}

Traced sub traced(int n) {
    return new Traced(n);
}

# a value of a type that the parser does not know
auto sub any(auto v) {
    return v;
}

# the results of an operator that takes the values as they are (/ with a list or hash element), of one that the
# parser can choose by the types of its operands (==), and of +
string sub show(auto div, auto eq, auto sum) {
    return sprintf("%y/%y/%y ", div, eq, sum);
}

bool sub note(auto div, auto eq, auto sum) {
    Notes += show(div, eq, sum);
    return True;
}

# the type of a list and of its first element
string sub show_list(auto v) {
    return sprintf("%s:%s ", v.fullType(), v[0].type());
}

# the type of a hash and of its member "k0"
string sub show_hash(auto v) {
    return sprintf("%s:%s ", v.fullType(), v.k0.type());
}

string sub show_value(auto v) {
    return sprintf("%s:%y ", v.type(), v);
}

# --- a list and a hash element in a loop

string sub loop_list() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(l[0] / 2, l[0] == 3, l[0] + 1);
        l = (3.5, 4.5);
    }
    return rv;
}

string sub loop_list_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(l[0] / 2, l[0] == 3, l[0] + 1);
        l = (3.5, 4.5);
    }
    return rv;
}

string sub loop_hash() {
    hash<auto> h = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(h.a / 2, h.a == 3, h.a + 1);
        h = {"a": 3.5};
    }
    return rv;
}

string sub loop_hash_twin() {
    hash<auto!> h = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(h.a / 2, h.a == 3, h.a + 1);
        h = {"a": 3.5};
    }
    return rv;
}

# --- by a closure: the variable keeps its declared type from the closure on (qore#10450)

string sub closure_list() {
    list<auto> l = ();
    code change = sub () { l = (3.5, 4.5); };
    l = (3, 4);
    string rv = show(l[0] / 2, l[0] == 3, l[0] + 1);
    change();
    return rv + show(l[0] / 2, l[0] == 3, l[0] + 1);
}

string sub closure_list_twin() {
    list<auto!> l = ();
    code change = sub () { l = (3.5, 4.5); };
    l = (3, 4);
    string rv = show(l[0] / 2, l[0] == 3, l[0] + 1);
    change();
    return rv + show(l[0] / 2, l[0] == 3, l[0] + 1);
}

string sub closure_hash() {
    hash<auto> h = {};
    code change = sub () { h = {"a": 3.5}; };
    h = {"a": 3};
    string rv = show(h.a / 2, h.a == 3, h.a + 1);
    change();
    return rv + show(h.a / 2, h.a == 3, h.a + 1);
}

string sub closure_hash_twin() {
    hash<auto!> h = {};
    code change = sub () { h = {"a": 3.5}; };
    h = {"a": 3};
    string rv = show(h.a / 2, h.a == 3, h.a + 1);
    change();
    return rv + show(h.a / 2, h.a == 3, h.a + 1);
}

# --- by a called function

sub set_globals() {
    GlobalList = (3.5, 4.5);
    GlobalListTwin = (3.5, 4.5);
    GlobalValue = 3.5;
    GlobalValueTwin = 3.5;
}

# a global variable keeps its declared type, whatever the parser saw assigned last (qore#10450)
string sub function_list() {
    set_globals();
    GlobalList = (3, 4);
    string rv = show(GlobalList[0] / 2, GlobalList[0] == 3, GlobalList[0] + 1);
    set_globals();
    return rv + show(GlobalList[0] / 2, GlobalList[0] == 3, GlobalList[0] + 1);
}

string sub function_list_twin() {
    set_globals();
    GlobalListTwin = (3, 4);
    string rv = show(GlobalListTwin[0] / 2, GlobalListTwin[0] == 3, GlobalListTwin[0] + 1);
    set_globals();
    return rv + show(GlobalListTwin[0] / 2, GlobalListTwin[0] == 3, GlobalListTwin[0] + 1);
}

sub set_parsed_global() {
    GlobalListParsed = (3.5, 4.5);
}

# the same without the first call, so that the parser comes to the assignment in the called function between the two
# reads: the first call of this function is a top-level statement, which is parsed before the functions
string sub function_list_parsed() {
    GlobalListParsed = (3, 4);
    string rv = show(GlobalListParsed[0] / 2, GlobalListParsed[0] == 3, GlobalListParsed[0] + 1);
    set_parsed_global();
    return rv + show(GlobalListParsed[0] / 2, GlobalListParsed[0] == 3, GlobalListParsed[0] + 1);
}

# a variable declared as auto is read as auto, as the type also allows no value
string sub function_value() {
    GlobalValue = 3;
    string rv = show(GlobalValue / 2, GlobalValue == 3, GlobalValue + 1);
    set_globals();
    return rv + show(GlobalValue / 2, GlobalValue == 3, GlobalValue + 1);
}

string sub function_value_twin() {
    GlobalValueTwin = 3;
    string rv = show(GlobalValueTwin / 2, GlobalValueTwin == 3, GlobalValueTwin + 1);
    set_globals();
    return rv + show(GlobalValueTwin / 2, GlobalValueTwin == 3, GlobalValueTwin + 1);
}

# --- map, map with select and the hash forms: a value is converted to the type of the result, or refused

string sub map_convert() {
    list<auto> l = (1.5, 2.5);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_list((map $1, l)) + show_list((map $1, l, $# >= 0))
            + show_hash((map {"k" + $#: $1}, l)) + show_hash((map {"k" + $#: $1}, l, $# >= 0));
        l = (1, 2);
    }
    return rv;
}

string sub map_convert_twin() {
    list<auto!> l = (1.5, 2.5);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_list((map $1, l)) + show_list((map $1, l, $# >= 0))
            + show_hash((map {"k" + $#: $1}, l)) + show_hash((map {"k" + $#: $1}, l, $# >= 0));
        l = (1, 2);
    }
    return rv;
}

string sub map_refuse(int form) {
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            switch (form) {
                case 0: rv += show_list((map $1, l)); break;
                case 1: rv += show_list((map $1, l, $# >= 0)); break;
                case 2: rv += show_hash((map {"k" + $#: $1}, l)); break;
                case 3: rv += show_hash((map {"k" + $#: $1}, l, $# >= 0)); break;
            }
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("a", "b");
    }
    return rv;
}

string sub map_refuse_twin(int form) {
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            switch (form) {
                case 0: rv += show_list((map $1, l)); break;
                case 1: rv += show_list((map $1, l, $# >= 0)); break;
                case 2: rv += show_hash((map {"k" + $#: $1}, l)); break;
                case 3: rv += show_hash((map {"k" + $#: $1}, l, $# >= 0)); break;
            }
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("a", "b");
    }
    return rv;
}

string sub map_refuse_all() {
    return map_refuse(0) + map_refuse(1) + map_refuse(2) + map_refuse(3);
}

string sub map_refuse_all_twin() {
    return map_refuse_twin(0) + map_refuse_twin(1) + map_refuse_twin(2) + map_refuse_twin(3);
}

# --- an operator around the call of a typed code reference that holds code without a declared return type: the parser
# --- chooses the int division by the declared type, which every mode uses

string sub typed_code() {
    code<int(int)> c = auto sub (int i) { return i ? any(3.5) : any(3); };
    return show(c(0) / 2, c(0) == 3, c(0) + 1) + show(c(1) / 2, c(1) == 3, c(1) + 1);
}

string sub typed_code_twin() {
    code c = auto sub (int i) { return i ? any(3.5) : any(3); };
    return show(c(0) / 2, c(0) == 3, c(0) + 1) + show(c(1) / 2, c(1) == 3, c(1) + 1);
}

# --- the body of a for statement, which is parsed after the iterator but runs before it: the parser chooses the float
# --- division, which every mode uses

string sub for_body() {
    list<auto> l;
    int n = 0;
    string rv = "";
    for (l = (3, 4); n < 2; l = (3.5, 4.5)) {
        rv += show(l[0] / 2, l[0] == 3, l[0] + 1);
        ++n;
    }
    return rv;
}

string sub for_body_twin() {
    list<auto!> l;
    int n = 0;
    string rv = "";
    for (l = (3, 4); n < 2; l = (3.5, 4.5)) {
        rv += show(l[0] / 2, l[0] == 3, l[0] + 1);
        ++n;
    }
    return rv;
}

# --- the condition of a do statement, which a continue statement reaches before the end of the body

string sub do_condition() {
    list<auto> l = (3, 4);
    int n = 0;
    Notes = "";
    do {
        ++n;
        l = (3.5, 4.5);
        if (n == 1) {
            continue;
        }
        l = (3, 4);
    } while (note(l[0] / 2, l[0] == 3, l[0] + 1) && n < 2);
    return Notes;
}

string sub do_condition_twin() {
    list<auto!> l = (3, 4);
    int n = 0;
    Notes = "";
    do {
        ++n;
        l = (3.5, 4.5);
        if (n == 1) {
            continue;
        }
        l = (3, 4);
    } while (note(l[0] / 2, l[0] == 3, l[0] + 1) && n < 2);
    return Notes;
}

# --- the order of destruction: a temporary object of a loop's condition is released before the body runs

string sub condition_temporary() {
    Trace = "";
    list<auto> l = (0, 1, 2);
    for (int i = 0; l[i] + traced(i).zero() < 2; ++i) {
        Trace += sprintf(" b%d", i);
    }
    return Trace + " end";
}

string sub condition_temporary_twin() {
    Trace = "";
    list<auto!> l = (0, 1, 2);
    for (int i = 0; l[i] + traced(i).zero() < 2; ++i) {
        Trace += sprintf(" b%d", i);
    }
    return Trace + " end";
}

# runs a row three times, so that its later calls run as native code in the jit mode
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

row("loop, list", \loop_list());
row("loop, list, twin", \loop_list_twin());
row("loop, hash", \loop_hash());
row("loop, hash, twin", \loop_hash_twin());
row("closure, list", \closure_list());
row("closure, list, twin", \closure_list_twin());
row("closure, hash", \closure_hash());
row("closure, hash, twin", \closure_hash_twin());
row("called function, list", \function_list());
row("called function, list, twin", \function_list_twin());
row("called function, value", \function_value());
row("called function, value, twin", \function_value_twin());
row("map, converted", \map_convert());
row("map, converted, twin", \map_convert_twin());
row("map, refused", \map_refuse_all());
row("map, refused, twin", \map_refuse_all_twin());
row("typed code", \typed_code());
row("typed code, twin", \typed_code_twin());
row("for body", \for_body());
row("for body, twin", \for_body_twin());
row("do condition", \do_condition());
row("do condition, twin", \do_condition_twin());
row("condition's temporary", \condition_temporary());
row("condition's temporary, twin", \condition_temporary_twin());

# this call makes the parser read the function here (see above)
function_list_parsed();
row("called function, list, parsed at its call", \function_list_parsed());
