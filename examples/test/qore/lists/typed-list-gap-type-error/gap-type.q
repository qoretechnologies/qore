%modern
# the cases of typed-list-gap-type-error.qtest (qore#6631): an assignment past the end of a list whose element type
# does not take NOTHING that also has a value of another type raises the gap error in every execution mode, as the
# AST interpreter checks the gap before the value

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! runs a case and prints its value or its error
sub t(string label, code c) {
    try {
        auto v = c();
        printf("%s: %y %s\n", label, v, v.fullType());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

# each function assigns v to an element of a list: "gap" leaves a gap, "end" is the element at the end of the list
# and "in range" is an existing element; the indices are constants, so that the compiled code stores the element of a
# local list directly (the IR ListIndexStore instruction, which the JIT and AOT code run with
# qore_rt_list_index_store_cow*())

#! a list<int> local with one element; the list is printed after an error, which must leave it as it was
auto sub local_list(string k, auto v) {
    list<int> l = (1,);
    try {
        switch (k) {
            case "gap": l[3] = v; break;
            case "end": l[1] = v; break;
            case "in range": l[0] = v; break;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("  l: %y %s\n", l, l.fullType());
        rethrow;
    }
    return l;
}

#! a list<softint> local with one element, whose element type converts a string
auto sub softint_list(string k, auto v) {
    list<softint> l = (1,);
    switch (k) {
        case "gap": l[3] = v; break;
        case "end": l[1] = v; break;
        case "in range": l[0] = v; break;
    }
    return l;
}

#! a *list<int> local with no value: the assignment creates the list
auto sub new_list(string k, auto v) {
    *list<int> l;
    switch (k) {
        case "gap": l[2] = v; break;
        case "end": l[0] = v; break;
        case "in range": l = (1,); l[0] = v; break;
    }
    return l;
}

#! a list<int> held by an auto local
auto sub auto_list(string k, auto v) {
    auto l = (1,);
    switch (k) {
        case "gap": l[3] = v; break;
        case "end": l[1] = v; break;
        case "in range": l[0] = v; break;
    }
    return l;
}

#! a list<int> local that another local shares, so that the store copies it first
auto sub shared_list(string k, auto v) {
    list<int> l = (1,);
    list<int> l2 = l;
    try {
        switch (k) {
            case "gap": l[3] = v; break;
            case "end": l[1] = v; break;
            case "in range": l[0] = v; break;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("  l: %y %s, l2: %y\n", l, l.fullType(), l2);
        rethrow;
    }
    return (l, l2);
}

#! a list<int> local captured by a closure
auto sub closure_list(string k, auto v) {
    list<int> l = (1,);
    code c = sub () {
        switch (k) {
            case "gap": l[3] = v; break;
            case "end": l[1] = v; break;
            case "in range": l[0] = v; break;
        }
    };
    c();
    return l;
}

#! a list<int> in a hash
auto sub hash_list(string k, auto v) {
    hash<string, list<int>> h = {"a": (1,)};
    switch (k) {
        case "gap": h.a[3] = v; break;
        case "end": h.a[1] = v; break;
        case "in range": h.a[0] = v; break;
    }
    return h;
}

our list<int> g;

#! a list<int> global
auto sub global_list(string k, auto v) {
    g = (1,);
    switch (k) {
        case "gap": g[3] = v; break;
        case "end": g[1] = v; break;
        case "in range": g[0] = v; break;
    }
    return g;
}

hash<string, code> cases = {
    "local": \local_list(),
    "softint": \softint_list(),
    "new": \new_list(),
    "auto": \auto_list(),
    "shared": \shared_list(),
    "closure": \closure_list(),
    "hash": \hash_list(),
    "global": \global_list(),
};
foreach hash<auto> i in (cases.pairIterator()) {
    string kind = i.key;
    code f = i.value;
    t(kind + " gap and wrong type", auto sub () { return f("gap", "x"); });
    t(kind + " gap and NOTHING", auto sub () { return f("gap", NOTHING); });
    t(kind + " gap and a value converted", auto sub () { return f("gap", "5"); });
    t(kind + " gap and a float", auto sub () { return f("gap", 2.5); });
    t(kind + " gap only", auto sub () { return f("gap", 4); });
    t(kind + " wrong type at the end", auto sub () { return f("end", "x"); });
    t(kind + " wrong type in range", auto sub () { return f("in range", "x"); });
    t(kind + " NOTHING at the end", auto sub () { return f("end", NOTHING); });
    t(kind + " at the end", auto sub () { return f("end", 4); });
}
