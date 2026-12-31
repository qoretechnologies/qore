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

# the results of /, == and +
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

# --- map, map with select and the hash forms: the values are stored as they are and decide the type of the result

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

string sub map_halve() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_select() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l, $1 > 0;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_select_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l, $1 > 0;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_nested() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_nested_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_filter() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = select (map $1 / 2, l), $1 > 0;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_filter_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = select (map $1 / 2, l), $1 > 0;
        rv += show_list(r) + show_value(r[0]);
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_store() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            list<int> r = map $1 / 2, l;
            rv += show_list(r) + show_value(r[0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_halve_store_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            list<int> r = map $1 / 2, l;
            rv += show_list(r) + show_value(r[0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_fold() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value((foldl $1 + $2, l) / 2) + show_value((foldl $1 + $2, (map $1 / 2, l)));
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_fold_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value((foldl $1 + $2, l) / 2) + show_value((foldl $1 + $2, (map $1 / 2, l)));
        l = (3.5, 4.75);
    }
    return rv;
}

string sub map_empty() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l;
        rv += sprintf("%s:%d ", r.fullType(), r.size());
        l = ();
    }
    return rv;
}

string sub map_empty_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = map $1 / 2, l;
        rv += sprintf("%s:%d ", r.fullType(), r.size());
        l = ();
    }
    return rv;
}

string sub map_empty_store() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        list<int> r = map $1 / 2, l;
        rv += sprintf("%s:%d ", r.fullType(), r.size());
        l = ();
    }
    return rv;
}

string sub map_empty_store_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        list<int> r = map $1 / 2, l;
        rv += sprintf("%s:%d ", r.fullType(), r.size());
        l = ();
    }
    return rv;
}

string sub map_empty_return() {
    code f = list<int> sub (bool empty) {
        list<auto> l = (3, 4);
        if (empty) {
            l = ();
        }
        return map $1 / 2, l;
    };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = f(i == 1);
        rv += sprintf("%s:%d ", r.fullType(), r.size());
    }
    return rv;
}

string sub map_empty_return_twin() {
    code f = list<int> sub (bool empty) {
        list<auto!> l = (3, 4);
        if (empty) {
            l = ();
        }
        return map $1 / 2, l;
    };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! r = f(i == 1);
        rv += sprintf("%s:%d ", r.fullType(), r.size());
    }
    return rv;
}

string sub map_take() {
    list<auto> l = (3, 4, 5);
    string rv = "";
    for (int i = 0; i < 3; ++i) {
        auto! r = take 2, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[1]);
        l = !i ? (3.5, 4.75, 5.5) : (3, 4.75, 5);
    }
    return rv;
}

string sub map_take_twin() {
    list<auto!> l = (3, 4, 5);
    string rv = "";
    for (int i = 0; i < 3; ++i) {
        auto! r = take 2, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[1]);
        l = !i ? (3.5, 4.75, 5.5) : (3, 4.75, 5);
    }
    return rv;
}

string sub map_take_while() {
    list<auto> l = (3, 4, 9);
    string rv = "";
    for (int i = 0; i < 3; ++i) {
        auto! r = takewhile $1 < 4, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[1]);
        l = !i ? (3.5, 4.75, 9.5) : (3, 4.75, 9);
    }
    return rv;
}

string sub map_take_while_twin() {
    list<auto!> l = (3, 4, 9);
    string rv = "";
    for (int i = 0; i < 3; ++i) {
        auto! r = takewhile $1 < 4, (map $1 / 2, l);
        rv += show_list(r) + show_value(r[1]);
        l = !i ? (3.5, 4.75, 9.5) : (3, 4.75, 9);
    }
    return rv;
}

# --- operators around the call of a typed code reference that holds code without a declared return type: the result can
# --- have a value of any type, whatever the declared type is

string sub typed_code() {
    code<int(int)> c = auto sub (int i) { return i ? any(3.5) : any(3); };
    return show(c(0) / 2, c(0) == 3, c(0) + 1) + show(c(1) / 2, c(1) == 3, c(1) + 1);
}

string sub typed_code_twin() {
    code c = auto sub (int i) { return i ? any(3.5) : any(3); };
    return show(c(0) / 2, c(0) == 3, c(0) + 1) + show(c(1) / 2, c(1) == 3, c(1) + 1);
}

string sub typed_code_order() {
    code<int(int)> c = auto sub (int i) { return i ? any(3.5) : any(3); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%y/%y/%y/%y/%y ", c(i) != 3, c(i) > 3, c(i) >= 4, c(i) <= 3, c(i) < 4);
    }
    return rv;
}

string sub typed_code_order_twin() {
    code c = auto sub (int i) { return i ? any(3.5) : any(3); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%y/%y/%y/%y/%y ", c(i) != 3, c(i) > 3, c(i) >= 4, c(i) <= 3, c(i) < 4);
    }
    return rv;
}

# the call is the right operand
string sub typed_code_right() {
    code<int(int)> c = auto sub (int i) { return i ? any(3.5) : any(3); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%s/%y/%y/%y/%y/%y ", (7 / c(i)).type(), 3 == c(i), 3 != c(i), 3 < c(i), 3 >= c(i), 4 > c(i));
    }
    return rv;
}

string sub typed_code_right_twin() {
    code c = auto sub (int i) { return i ? any(3.5) : any(3); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%s/%y/%y/%y/%y/%y ", (7 / c(i)).type(), 3 == c(i), 3 != c(i), 3 < c(i), 3 >= c(i), 4 > c(i));
    }
    return rv;
}

# code with the declared return type float and bool
string sub typed_code_float_bool() {
    code<float(int)> f = auto sub (int i) { return i ? any(3.5) : any(3); };
    code<bool(int)> b = auto sub (int i) { return i ? any(True) : any(2); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%y/%y ", f(i) / 2, b(i) == True);
    }
    return rv;
}

string sub typed_code_float_bool_twin() {
    code f = auto sub (int i) { return i ? any(3.5) : any(3); };
    code b = auto sub (int i) { return i ? any(True) : any(2); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += sprintf("%y/%y ", f(i) / 2, b(i) == True);
    }
    return rv;
}

# no value is not equal to a hash, and a string is compared as a string
string sub typed_code_other() {
    code<int(int)> c = auto sub (int i) { return i ? any("3.0") : any(NOTHING); };
    hash<auto> h = {};
    return sprintf("%y/%y %y/%y", c(0) == h, c(0) != h, c(1) == 3, c(1) != 3);
}

string sub typed_code_other_twin() {
    code c = auto sub (int i) { return i ? any("3.0") : any(NOTHING); };
    hash<auto> h = {};
    return sprintf("%y/%y %y/%y", c(0) == h, c(0) != h, c(1) == 3, c(1) != 3);
}

# the cases with an operator of a switch statement, for an int, a float, a number and a string
string sub typed_code_switch() {
    code<int(int)> c = auto sub (int i) {
        switch (i) {
            case 0: return any(3);
            case 1: return any(3.5);
            case 2: return any(3.5n);
        }
        return any("4");
    };
    string rv = "";
    for (int i = 0; i < 4; ++i) {
        switch (c(i)) {
            case > 3: rv += "above "; break;
            case >= 3: rv += "three "; break;
            default: rv += "below "; break;
        }
    }
    return rv;
}

string sub typed_code_switch_twin() {
    code c = auto sub (int i) {
        switch (i) {
            case 0: return any(3);
            case 1: return any(3.5);
            case 2: return any(3.5n);
        }
        return any("4");
    };
    string rv = "";
    for (int i = 0; i < 4; ++i) {
        switch (c(i)) {
            case > 3: rv += "above "; break;
            case >= 3: rv += "three "; break;
            default: rv += "below "; break;
        }
    }
    return rv;
}

# the value that the iterate operator makes a single-value iterator of
string sub typed_code_iterate() {
    code<float(int)> c = auto sub (int i) { return i ? any(True) : any(3.5); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! it = iterate c(i);
        while (it.next()) {
            rv += show_value(it.getValue());
        }
    }
    return rv;
}

string sub typed_code_iterate_twin() {
    code c = auto sub (int i) { return i ? any(True) : any(3.5); };
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! it = iterate c(i);
        while (it.next()) {
            rv += show_value(it.getValue());
        }
    }
    return rv;
}

# variables declared as int
string sub declared_int() {
    int i = 3;
    int j = 2;
    return sprintf("%y/%y/%y/%y/%y/%y/%y", i / j, i == 3, i != 3, i > 3, i >= 4, i <= 3, i < 4);
}

# --- += -= ++ and -- on a member, an element and a key in a loop

hashdecl Counter {
    int n;
}

string sub lvalue_hashdecl() {
    hash<auto> h = <Counter>{"n": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(h.n += 1);
        rv += show_value(h.n -= 1);
        rv += show_value(++h.n);
        rv += show_value(--h.n);
        rv += show_value(h.n++);
        rv += show_value(h.n--);
        h = {"n": 3.5};
    }
    return rv;
}

string sub lvalue_hashdecl_twin() {
    hash<auto!> h = <Counter>{"n": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(h.n += 1);
        rv += show_value(h.n -= 1);
        rv += show_value(++h.n);
        rv += show_value(--h.n);
        rv += show_value(h.n++);
        rv += show_value(h.n--);
        h = {"n": 3.5};
    }
    return rv;
}

string sub lvalue_list() {
    list<auto> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(l[0] += 1);
        rv += show_value(l[0] -= 1);
        rv += show_value(++l[0]);
        rv += show_value(--l[0]);
        rv += show_value(l[0]++);
        rv += show_value(l[0]--);
        l = (3.5, 4.5);
    }
    return rv;
}

string sub lvalue_list_twin() {
    list<auto!> l = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(l[0] += 1);
        rv += show_value(l[0] -= 1);
        rv += show_value(++l[0]);
        rv += show_value(--l[0]);
        rv += show_value(l[0]++);
        rv += show_value(l[0]--);
        l = (3.5, 4.5);
    }
    return rv;
}

string sub lvalue_hash() {
    hash<auto> h = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(h.a += 1);
        rv += show_value(h.a -= 1);
        rv += show_value(++h.a);
        rv += show_value(--h.a);
        rv += show_value(h.a++);
        rv += show_value(h.a--);
        h = {"a": 3.5};
    }
    return rv;
}

string sub lvalue_hash_twin() {
    hash<auto!> h = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show_value(h.a += 1);
        rv += show_value(h.a -= 1);
        rv += show_value(++h.a);
        rv += show_value(--h.a);
        rv += show_value(h.a++);
        rv += show_value(h.a--);
        h = {"a": 3.5};
    }
    return rv;
}

# --- the body of a for statement, which is parsed after the iterator but runs before it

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
row("map, halved", \map_halve());
row("map, halved, twin", \map_halve_twin());
row("map, halved, with select", \map_halve_select());
row("map, halved, with select, twin", \map_halve_select_twin());
row("map, halved, then map", \map_halve_nested());
row("map, halved, then map, twin", \map_halve_nested_twin());
row("map, halved, then select", \map_halve_filter());
row("map, halved, then select, twin", \map_halve_filter_twin());
row("map, halved, stored in a list<int>", \map_halve_store());
row("map, halved, stored in a list<int>, twin", \map_halve_store_twin());
row("fold, halved", \map_fold());
row("fold, halved, twin", \map_fold_twin());
row("map, no element", \map_empty());
row("map, no element, twin", \map_empty_twin());
row("map, no element, stored in a list<int>", \map_empty_store());
row("map, no element, stored in a list<int>, twin", \map_empty_store_twin());
row("map, no element, returned as a list<int>", \map_empty_return());
row("map, no element, returned as a list<int>, twin", \map_empty_return_twin());
row("map, halved, then take", \map_take());
row("map, halved, then take, twin", \map_take_twin());
row("map, halved, then takewhile", \map_take_while());
row("map, halved, then takewhile, twin", \map_take_while_twin());
row("typed code", \typed_code());
row("typed code, twin", \typed_code_twin());
row("typed code, order", \typed_code_order());
row("typed code, order, twin", \typed_code_order_twin());
row("typed code, right operand", \typed_code_right());
row("typed code, right operand, twin", \typed_code_right_twin());
row("typed code, float and bool", \typed_code_float_bool());
row("typed code, float and bool, twin", \typed_code_float_bool_twin());
row("typed code, no value and a string", \typed_code_other());
row("typed code, no value and a string, twin", \typed_code_other_twin());
row("typed code, switch", \typed_code_switch());
row("typed code, switch, twin", \typed_code_switch_twin());
row("typed code, iterated", \typed_code_iterate());
row("typed code, iterated, twin", \typed_code_iterate_twin());
row("+= to --, member of a hashdecl", \lvalue_hashdecl());
row("+= to --, member of a hashdecl, twin", \lvalue_hashdecl_twin());
row("+= to --, list element", \lvalue_list());
row("+= to --, list element, twin", \lvalue_list_twin());
row("+= to --, hash key", \lvalue_hash());
row("+= to --, hash key, twin", \lvalue_hash_twin());
row("declared int", \declared_int());
row("for body", \for_body());
row("for body, twin", \for_body_twin());
row("do condition", \do_condition());
row("do condition, twin", \do_condition_twin());
row("condition's temporary", \condition_temporary());
row("condition's temporary, twin", \condition_temporary_twin());

# this call makes the parser read the function here (see above)
function_list_parsed();
row("called function, list, parsed at its call", \function_list_parsed());
