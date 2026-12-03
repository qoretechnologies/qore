# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# an exception in the code of a functional operator that runs with its implicit arguments, in a try block of an
# outlined helper, restores the implicit arguments and releases the current element before the operator's partial
# result and the statement's temporaries, as in the function that is not outlined (qore#6379); see
# AOTOutlineExceptionScopes.qtest

%modern
class Tracked {
    public {
        string n;
    }
    constructor(string n) {
        self.n = n;
    }
    destructor() {
        printf("release %s\n", n);
    }
}

#! an iterator whose getValue() creates a new object, so that only the current element is alive
class TrackedIt inherits AbstractIterator {
    public {
        int i = 0;
        int n;
    }
    constructor(int n) {
        self.n = n;
    }
    bool next() {
        ++i;
        return i <= n;
    }
    auto getValue() {
        return new Tracked("it" + i);
    }
    bool valid() {
        return i > 0 && i <= n;
    }
}

Tracked sub fail_on(Tracked t, string name) {
    if (t.n == name) {
        throw "BODY", t.n;
    }
    return t;
}

string sub args(list<auto> a) {
    return (map $1.typeCode() == NT_STRING ? $1 : "-", a).join(",");
}

sub mapRaises(...) {
    printf("map:\n");
    try {
        list r = map ($2 ?? fail_on($1, "it2")), new TrackedIt(3);
        printf("size %d\n", r.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s %s argv %s\n", ex.err, ex.desc, args(argv));
    }
    list r = map ($2 ?? $1.n + ":" + $#), new TrackedIt(2);
    printf("again %y argv %s\n", r, args(argv));
}

sub nestedRaises(...) {
    printf("nested:\n");
    try {
        list r = map (map fail_on($1, "it2"), new TrackedIt($1.n == "it2" ? 3 : 1)), new TrackedIt(2);
        printf("size %d\n", r.size());
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s %s argv %s\n", ex.err, ex.desc, args(argv));
    }
}

mapRaises("a", "b");
nestedRaises("a", "b");
printf("done\n");
