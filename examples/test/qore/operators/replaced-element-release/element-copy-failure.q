#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The second fixture of replaced-element-release.qtest: see there; prints one line per check

%modern
%allow-weak-references

#! the size of the list stored: its copy needs an allocation of more than FailSize bytes, which no other step does
const Size = 2000;
#! the least size of the allocation that fails
const FailSize = 8000;

our auto designated;

list<auto> sub values() {
    list<auto> l = ();
    for (int i = 0; i < Size; ++i) {
        push l, "a value that is long enough " + i;
    }
    return l;
}

#! returns the size of the list and the number of its elements that have their values
string sub whole(list<auto> v) {
    int n = 0;
    foreach auto s in (v) {
        if (s == "a value that is long enough " + $#) {
            ++n;
        }
    }
    return sprintf("%d %d", v.size(), n);
}

# the store is in the function itself, so that compiled code makes it with its own store of an element

string sub list_unused() {
    list<auto> v = values();
    designated := v;
    list<auto> l = (1, (2,), "x");
    string err = "none";
    call_function("dbg_fail_allocation", 1, FailSize);
    try {
        l[0] = v;
        call_function("dbg_fail_allocation", 0);
    } catch (hash<ExceptionInfo> ex) {
        call_function("dbg_fail_allocation", 0);
        err = ex.err;
    }
    return sprintf("%s / %s / %y", err, whole(v), l);
}

string sub list_used() {
    list<auto> v = values();
    designated := v;
    list<auto> l = (1, (2,), "x");
    string err = "none";
    auto x = "not assigned";
    call_function("dbg_fail_allocation", 1, FailSize);
    try {
        x = (l[1] = v);
        call_function("dbg_fail_allocation", 0);
    } catch (hash<ExceptionInfo> ex) {
        call_function("dbg_fail_allocation", 0);
        err = ex.err;
    }
    return sprintf("%s / %s / %y %y", err, whole(v), l, x);
}

# compiled code raises the exception of a failed hash store in the caller of the function

#! the list that the hash stores take
our list<auto> stored;

auto sub hash_unused() {
    hash<auto> h = {"a": 1, "b": (2,)};
    call_function("dbg_fail_allocation", 1, FailSize);
    h.a = stored;
    return h;
}

auto sub hash_used(string k) {
    hash<auto> h = {"a": 1, "b": (2,)};
    call_function("dbg_fail_allocation", 1, FailSize);
    auto x = (h{k} = stored);
    return x;
}

string sub hash_store(code store) {
    stored = values();
    designated := stored;
    string err = "none";
    try {
        store();
        call_function("dbg_fail_allocation", 0);
    } catch (hash<ExceptionInfo> ex) {
        call_function("dbg_fail_allocation", 0);
        err = ex.err;
    }
    return sprintf("%s / %s", err, whole(stored));
}

sub main() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        printf("no failing allocations in this build\n");
        return;
    }
    printf("list unused: %s\n", list_unused());
    printf("list used: %s\n", list_used());
    printf("hash unused: %s\n", hash_store(\hash_unused()));
    printf("hash used: %s\n", hash_store(auto sub () { return hash_used("b"); }));
}

main();
