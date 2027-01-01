#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the result of + with two hashes as an argument for a hash parameter: the hash is in a variable of an auto type whose
# value gets another type than the parser saw last (qore#9916).  See operators.q

%modern

string sub take_hash(hash<string, int> h) {
    return sprintf("%d keys ", h.size());
}

# the error of a refused argument has one of two codes: the parser knows the variant of the call in one form of the row
# and not in the other
string sub refused(hash<ExceptionInfo> ex) {
    return ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR" ? "refused" : ex.err;
}

# --- the result as an argument: the first value has the type of the parameter, the second one is refused

string sub pass_hash_hash() {
    hash<auto> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_hash(v + v);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = {"a": "x"};
    }
    return rv;
}

string sub pass_hash_hash_twin() {
    hash<auto!> v = {"a": 3};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += take_hash(v + v);
        } catch (hash<ExceptionInfo> ex) {
            rv += refused(ex);
        }
        v = {"a": "x"};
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

row("hash + hash passed on", \pass_hash_hash());
row("hash + hash passed on, twin", \pass_hash_hash_twin());
