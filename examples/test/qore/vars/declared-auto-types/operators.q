#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# + with lists and hashes, slices and the iterate operator on a variable of an auto type whose value gets another type
# than the parser saw last (qore#9916).  Each row stands beside its twin ("... twin"), the same code with a type that
# the parser does not narrow (list<auto!>, hash<auto!>, auto!).  See ../declared-auto-types.qtest

%modern

# the results of an operator that takes the values as they are (/ with a list or hash element) and of +
string sub show(auto div, auto sum) {
    return sprintf("%y/%y ", div, sum);
}

string sub show_value(auto v) {
    return sprintf("%s:%y ", v.type(), v);
}

string sub take_list(list<int> l) {
    return sprintf("%d elements ", l.size());
}

string sub take_slice(list<*int> l) {
    return sprintf("%d elements ", l.size());
}

string sub take_int(int i) {
    return sprintf("%d ", i);
}

# the error of a refused argument has one of two codes: the parser knows the variant of the call in one form of the row
# and not in the other
string sub refused(hash<ExceptionInfo> ex) {
    return ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR" ? "refused" : ex.err;
}

# --- the values of the result

string sub list_list() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + v)[2] / 2, (v + v)[2] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub list_list_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + v)[2] / 2, (v + v)[2] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub list_int() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + 5)[0] / 2, (v + 5)[0] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub list_int_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + 5)[0] / 2, (v + 5)[0] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub int_list() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((5 + v)[1] / 2, (5 + v)[1] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub int_list_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((5 + v)[1] / 2, (5 + v)[1] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub hash_hash() {
    hash<auto> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + v).a / 2, (v + v).a + 1);
        v = {"a": 3.5};
    }
    return rv;
}

string sub hash_hash_twin() {
    hash<auto!> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + v).a / 2, (v + v).a + 1);
        v = {"a": 3.5};
    }
    return rv;
}

string sub hash_literal() {
    hash<auto> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + {"b": 1}).a / 2, (v + {"b": 1}).a + 1);
        v = {"a": 3.5};
    }
    return rv;
}

string sub hash_literal_twin() {
    hash<auto!> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show((v + {"b": 1}).a / 2, (v + {"b": 1}).a + 1);
        v = {"a": 3.5};
    }
    return rv;
}

string sub range_slice() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(v[0..1][0] / 2, v[0..1][0] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub range_slice_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(v[0..1][0] / 2, v[0..1][0] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub selectors() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(v[1, 0][1] / 2, v[1, 0][1] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub selectors_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += show(v[1, 0][1] / 2, v[1, 0][1] + 1);
        v = (3.5, 4.5);
    }
    return rv;
}

string sub iterate_map() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += (foldl $1 + $2, (map show_value($1 + 1), (iterate v)));
        v = (3.5, 4.5);
    }
    return rv;
}

string sub iterate_map_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += (foldl $1 + $2, (map show_value($1 + 1), (iterate v)));
        v = (3.5, 4.5);
    }
    return rv;
}

string sub iterate_object() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto it = iterate v;
        while (it.next()) {
            rv += show_value(it.getValue() + 1);
        }
        v = (3.5, 4.5);
    }
    return rv;
}

string sub iterate_object_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        auto! it = iterate v;
        while (it.next()) {
            rv += show_value(it.getValue() + 1);
        }
        v = (3.5, 4.5);
    }
    return rv;
}

# --- the result as an argument: the first value has the type of the parameter, the second one is refused

string sub pass_list_list() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_list(v + v);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_list_list_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_list(v + v);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_list_int() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_list(v + 5);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_list_int_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_list(v + 5);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_range_slice() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_slice(v[0..1]);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_range_slice_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_slice(v[0..1]);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_selectors() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_slice(v[1, 0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_selectors_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_slice(v[1, 0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_iterated() {
    list<auto> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += (foldl $1 + $2, (map take_int($1), (iterate v)));
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
}

string sub pass_iterated_twin() {
    list<auto!> v = (3, 4);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += (foldl $1 + $2, (map take_int($1), (iterate v)));
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = ("a", "b");
    }
    return rv;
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

row("list + list", \list_list());
row("list + list, twin", \list_list_twin());
row("list + int", \list_int());
row("list + int, twin", \list_int_twin());
row("int + list", \int_list());
row("int + list, twin", \int_list_twin());
row("hash + hash", \hash_hash());
row("hash + hash, twin", \hash_hash_twin());
row("hash + literal", \hash_literal());
row("hash + literal, twin", \hash_literal_twin());
row("range slice", \range_slice());
row("range slice, twin", \range_slice_twin());
row("list of selectors", \selectors());
row("list of selectors, twin", \selectors_twin());
row("iterate in map", \iterate_map());
row("iterate in map, twin", \iterate_map_twin());
row("iterator object", \iterate_object());
row("iterator object, twin", \iterate_object_twin());
row("list + list passed on", \pass_list_list());
row("list + list passed on, twin", \pass_list_list_twin());
row("list + int passed on", \pass_list_int());
row("list + int passed on, twin", \pass_list_int_twin());
row("range slice passed on", \pass_range_slice());
row("range slice passed on, twin", \pass_range_slice_twin());
row("list of selectors passed on", \pass_selectors());
row("list of selectors passed on, twin", \pass_selectors_twin());
row("iterated value passed on", \pass_iterated());
row("iterated value passed on, twin", \pass_iterated_twin());
