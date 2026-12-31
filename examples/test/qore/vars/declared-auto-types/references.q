#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# variables of a reference type (qore#9916): the lvalue that a reference names can get a value of another type than the
# target type of the reference, if its own type is wider.  Compiled code takes the value as it is, and a parameter that
# does not accept it refuses it.  Each row stands beside its twin ("... twin"), the same code with a type that the
# parser does not narrow.  See ../declared-auto-types.qtest

%modern

our list<auto> GlobalHashes;
our list<auto!> GlobalHashesTwin;
our list<auto> GlobalLists;
our list<auto!> GlobalListsTwin;
our list<auto> GlobalInts;
our list<auto!> GlobalIntsTwin;

# the results of an operator that takes the values as they are (/ with a list or hash element), of one that the
# parser can choose by the types of its operands (==), and of +
string sub show(auto div, auto eq, auto sum) {
    return sprintf("%y/%y/%y ", div, eq, sum);
}

string sub show_value(auto v) {
    return sprintf("%s:%y ", v.type(), v);
}

# --- through a reference

sub set_list(reference<list<auto>> r) {
    r = (3.5, 4.5);
}

sub set_list_twin(reference<list<auto!>> r) {
    r = (3.5, 4.5);
}

sub set_hash(reference<hash<auto>> r) {
    r = {"a": 3.5};
}

sub set_hash_twin(reference<hash<auto!>> r) {
    r = {"a": 3.5};
}

string sub reference_list() {
    list<auto> l = (3, 4);
    string rv = show(l[0] / 2, l[0] == 3, l[0] + 1);
    set_list(\l);
    return rv + show(l[0] / 2, l[0] == 3, l[0] + 1);
}

string sub reference_list_twin() {
    list<auto!> l = (3, 4);
    string rv = show(l[0] / 2, l[0] == 3, l[0] + 1);
    set_list_twin(\l);
    return rv + show(l[0] / 2, l[0] == 3, l[0] + 1);
}

string sub reference_hash() {
    hash<auto> h = {"a": 3};
    string rv = show(h.a / 2, h.a == 3, h.a + 1);
    set_hash(\h);
    return rv + show(h.a / 2, h.a == 3, h.a + 1);
}

string sub reference_hash_twin() {
    hash<auto!> h = {"a": 3};
    string rv = show(h.a / 2, h.a == 3, h.a + 1);
    set_hash_twin(\h);
    return rv + show(h.a / 2, h.a == 3, h.a + 1);
}

# --- an int read through a reference to a hash that is an element of a list

sub set_global_hashes() {
    GlobalHashes = ({"a": 3.5},);
    GlobalHashesTwin = ({"a": 3.5},);
}

string sub read_int(reference<hash<string, int>> r) {
    string rv = show_value(r.a);
    set_global_hashes();
    return rv + show_value(r.a);
}

string sub read_int_twin(reference<hash<auto>> r) {
    string rv = show_value(r.a);
    set_global_hashes();
    return rv + show_value(r.a);
}

string sub reference_element() {
    GlobalHashes = ({"a": 3},);
    return read_int(\GlobalHashes[0]);
}

string sub reference_element_twin() {
    GlobalHashesTwin = ({"a": 3},);
    return read_int_twin(\GlobalHashesTwin[0]);
}

# --- a reference to an element that is passed on to a parameter with an element type, or used in an operator whose
# --- result is passed on: the first value has the type, the second one is refused

sub set_global_values() {
    GlobalLists = (("a", "b"),);
    GlobalListsTwin = (("a", "b"),);
    GlobalHashes = ({"a": "x"},);
    GlobalHashesTwin = ({"a": "x"},);
    GlobalInts = (3.5, 4.5);
    GlobalIntsTwin = (3.5, 4.5);
}

string sub take_list(list<int> l) {
    return sprintf("%d elements ", l.size());
}

string sub take_hash(hash<string, int> h) {
    return sprintf("%d keys ", h.size());
}

string sub take_int(int i) {
    return sprintf("%d ", i);
}

# the error of a refused argument has one of two codes: the parser knows the variant of the call in one form of the row
# and not in the other
string sub refused(hash<ExceptionInfo> ex) {
    return ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR" ? "refused" : ex.err;
}

string sub pass_list(reference<list<int>> r) {
    string rv = take_list(r);
    set_global_values();
    try {
        return rv + take_list(r);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_list() {
    GlobalLists = ((1, 2),);
    return pass_list(\GlobalLists[0]);
}

string sub pass_list_twin(reference<auto> r) {
    string rv = take_list(r);
    set_global_values();
    try {
        return rv + take_list(r);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_list_twin() {
    GlobalListsTwin = ((1, 2),);
    return pass_list_twin(\GlobalListsTwin[0]);
}

string sub pass_hash(reference<hash<string, int>> r) {
    string rv = take_hash(r);
    set_global_values();
    try {
        return rv + take_hash(r);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_hash() {
    GlobalHashes = ({"a": 3},);
    return pass_hash(\GlobalHashes[0]);
}

string sub pass_hash_twin(reference<auto> r) {
    string rv = take_hash(r);
    set_global_values();
    try {
        return rv + take_hash(r);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_hash_twin() {
    GlobalHashesTwin = ({"a": 3},);
    return pass_hash_twin(\GlobalHashesTwin[0]);
}

string sub pass_sum(reference<int> r) {
    string rv = take_int(r + 1);
    set_global_values();
    try {
        return rv + take_int(r + 1);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_sum() {
    GlobalInts = (3, 4);
    return pass_sum(\GlobalInts[0]);
}

string sub pass_sum_twin(reference<auto> r) {
    string rv = take_int(r + 1);
    set_global_values();
    try {
        return rv + take_int(r + 1);
    } catch (hash<ExceptionInfo> ex) {
        return rv + refused(ex);
    }
}

string sub element_sum_twin() {
    GlobalIntsTwin = (3, 4);
    return pass_sum_twin(\GlobalIntsTwin[0]);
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

row("reference, list", \reference_list());
row("reference, list, twin", \reference_list_twin());
row("reference, hash", \reference_hash());
row("reference, hash, twin", \reference_hash_twin());
row("reference to an element", \reference_element());
row("reference to an element, twin", \reference_element_twin());
row("list passed on", \element_list());
row("list passed on, twin", \element_list_twin());
row("hash passed on", \element_hash());
row("hash passed on, twin", \element_hash_twin());
row("sum passed on", \element_sum());
row("sum passed on, twin", \element_sum_twin());
