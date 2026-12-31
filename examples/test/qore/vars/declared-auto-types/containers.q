#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# calls whose argument is a variable of the declared type of the parameter, a list or a hash with an element type, with
# and without a value (qore#9916): compiled code can make such a call without a check of the argument, and a Debug build
# asserts there that the value has the element type.  See ../declared-auto-types.qtest

%modern

string sub take_list(list<int> v) {
    int sum = 0;
    foreach int i in (v) {
        sum += i;
    }
    return sprintf("%d", sum);
}

string sub given_list() {
    list<int> v = (1, 2);
    return take_list(v);
}

string sub take_optional_list(*list<int> v) {
    if (!exists v) {
        return "none";
    }
    int sum = 0;
    foreach int i in (v) {
        sum += i;
    }
    return sprintf("%d", sum);
}

string sub given_optional_list() {
    *list<int> v = (1, 2);
    return take_optional_list(v);
}

string sub empty_optional_list() {
    *list<int> v = NOTHING;
    return take_optional_list(v);
}

string sub take_optional_hash(*hash<string, int> v) {
    if (!exists v) {
        return "none";
    }
    int sum = 0;
    foreach int i in (v.values()) {
        sum += i;
    }
    return sprintf("%d", sum);
}

string sub given_optional_hash() {
    *hash<string, int> v = {"a": 1, "b": 2};
    return take_optional_hash(v);
}

string sub empty_optional_hash() {
    *hash<string, int> v = NOTHING;
    return take_optional_hash(v);
}

string sub take_soft_list(softlist<int> v) {
    int sum = 0;
    foreach int i in (v) {
        sum += i;
    }
    return sprintf("%d", sum);
}

string sub given_soft_list() {
    softlist<int> v = (1, 2);
    return take_soft_list(v);
}

string sub empty_soft_list() {
    softlist<int> v = NOTHING;
    return take_soft_list(v);
}

string sub take_optional_soft_list(*softlist<int> v) {
    if (!exists v) {
        return "none";
    }
    int sum = 0;
    foreach int i in (v) {
        sum += i;
    }
    return sprintf("%d", sum);
}

string sub given_optional_soft_list() {
    *softlist<int> v = (1, 2);
    return take_optional_soft_list(v);
}

string sub empty_optional_soft_list() {
    *softlist<int> v = NOTHING;
    return take_optional_soft_list(v);
}

string sub take_list_of_lists(list<list<int>> v) {
    int sum = 0;
    foreach list<int> e in (v) {
        foreach int i in (e) {
            sum += i;
        }
    }
    return sprintf("%d", sum);
}

string sub given_list_of_lists() {
    list<list<int>> v = ((1, 2), (3, 4));
    return take_list_of_lists(v);
}

string sub take_list_of_optional(list<*int> v) {
    int sum = 0;
    foreach *int i in (v) {
        if (exists i) {
            sum += i;
        }
    }
    return sprintf("%d", sum);
}

string sub given_list_of_optional() {
    list<*int> v = (1, NOTHING, 2);
    return take_list_of_optional(v);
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

row("list", \given_list());
row("optional list", \given_optional_list());
row("optional list, no value", \empty_optional_list());
row("optional hash", \given_optional_hash());
row("optional hash, no value", \empty_optional_hash());
row("soft list", \given_soft_list());
row("soft list, no value", \empty_soft_list());
row("optional soft list", \given_optional_soft_list());
row("optional soft list, no value", \empty_optional_soft_list());
row("list of lists", \given_list_of_lists());
row("list of optional", \given_list_of_optional());
