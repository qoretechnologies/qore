%modern
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
# the comparisons and constant-key member reads of TryTypedFastPaths.qtest, each inside a try block (qore#7904)

hashdecl T {
    int e = 1;
    string s = "x";
}

class C {
    public {
        int m = 2;
    }
    private {
        int p = 3;
    }
}

class G {
    memberGate(string k) {
        log += "gate:" + k;
        throw "GATE-ERR", k;
    }
}

class Marker {
    private {
        string name;
    }
    constructor(string n) {
        name = n;
    }
    destructor() {
        log += "~" + name;
    }
    string get() {
        return name;
    }
}

list<string> log;

#! records the evaluation of an operand
auto sub L(string s, auto v) {
    log += s;
    return v;
}

#! the result of a comparison of every kind against each loop counter
string sub cmp_any(auto v, int n) {
    int c;
    for (int i = 0; i < n; ++i) {
        try {
            if (v != i) {
                ++c;
            }
            if (v == i) {
                c += 10;
            }
            if (v < i) {
                c += 100;
            }
            if (v <= i) {
                c += 1000;
            }
            if (v > i) {
                c += 10000;
            }
            if (v >= i) {
                c += 100000;
            }
            c += (v <=> i);
            if (v === i) {
                c += 1000000;
            }
            if (v !== i) {
                c += 10000000;
            }
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s: %s at %s:%d", ex.err, ex.desc, basename(ex.file), ex.line);
        }
    }
    return c.toString();
}

#! typed comparisons, whose operands are proven types
string sub cmp_typed(int a, float f, string s, int n) {
    int c;
    for (int i = 0; i < n; ++i) {
        try {
            if (a != i) {
                ++c;
            }
            if (f < i) {
                c += 10;
            }
            if (s == i.toString()) {
                c += 100;
            }
            c += (f <=> 1.0);
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s: %s at %s:%d", ex.err, ex.desc, basename(ex.file), ex.line);
        }
    }
    return c.toString();
}

#! a comparison that can raise, with operands whose evaluation is logged and a temporary object
string sub cmp_raise(auto a, auto b, int op) {
    log = ();
    try {
        auto r;
        switch (op) {
            case 0: r = L("l", a) == L("r", b); break;
            case 1: r = L("l", a) != L("r", b); break;
            case 2: r = L("l", a) < L("r", b); break;
            case 3: r = L("l", a) <= L("r", b); break;
            case 4: r = L("l", a) > L("r", b); break;
            case 5: r = L("l", a) >= L("r", b); break;
            case 6: r = L("l", a) <=> L("r", b); break;
            case 7: r = L("l", a) === L("r", b); break;
            case 8: r = L("l", a) !== L("r", b); break;
            case 9: r = new Marker("t").get() == L("r", b); break;
            # the left operand is a temporary string, the result of a call, which the exception releases
            case 10: r = convert_encoding(L("l", a), "ISO-8859-1") == L("r", b); break;
        }
        log += "after";
        return sprintf("%y %y", r, log);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s at %s:%d %y", ex.err, ex.desc, basename(ex.file), ex.line, log);
    }
}

#! a comparison of floats, which raises for NaN
string sub cmp_float(float f, int n, bool right) {
    int c;
    for (int i = 0; i < n; ++i) {
        try {
            if (right) {
                c += (i.toFloat() <=> f);
            } else {
                c += (f <=> i.toFloat());
            }
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s: %s at %s:%d c=%d", ex.err, ex.desc, basename(ex.file), ex.line, c);
        }
    }
    return c.toString();
}

#! the member of a hashdecl hash
int sub key_typed(hash<T> h, int n) {
    int c;
    for (int i = 0; i < n; ++i) {
        try {
            c += h.e;
        } catch (hash<ExceptionInfo> ex) {
            return -1;
        }
    }
    return c;
}

#! the member of a hashdecl hash that may be NOTHING
string sub key_optional(*hash<T> h) {
    try {
        return sprintf("%y %y", h.e, h.s);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s at %s:%d", ex.err, ex.desc, basename(ex.file), ex.line);
    }
}

#! a constant-key member read of a value of any type
string sub key_auto(auto h, int op) {
    log = ();
    try {
        auto r;
        switch (op) {
            case 0: r = h.e; break;
            case 1: r = h.nokey; break;
            case 2: r = h.p; break;
            case 3: r = h.m; break;
            case 4: r = h{"e"}; break;
            case 5: r = new Marker("k").get() + L("v", h.m); break;
            # the base is a temporary, the result of a call, which the exception releases
            case 6: r = L("b", h).m; break;
        }
        log += "after";
        return sprintf("%y %y", r, log);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s at %s:%d %y", ex.err, ex.desc, basename(ex.file), ex.line, log);
    }
}

#! the member of an object of a class type
string sub key_object(bool del) {
    C c();
    if (del) {
        delete c;
    }
    try {
        return sprintf("%y", c.m);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s at %s:%d", ex.err, ex.desc, basename(ex.file), ex.line);
    }
}

#! a comparison that keeps its exception edge and an arithmetic invoke that loses its edge in one block of a try block
#! (the late exception-edge elision of the invoke): the handler reads a local assigned before and in the block
int sub cmp_elided_invoke(*int value, auto a, auto b) {
    int c = 10;
    for (int i = 0; i < 2; ++i) {
        try {
            c = 1;
            # the comparison and the multiplication are in one block: a ternary between them would make a diamond
            bool ne = a != b;
            int r = (value * 3) + c;
            c = ne ? r : -r;
        } catch (hash<ExceptionInfo> ex) {
            return -c;
        }
    }
    return c;
}

C deleted();
delete deleted;
string iso = convert_encoding("abc", "ISO-8859-1");
string euro = "€uro";

# every function is called twice: native code runs from the second call in tiered execution
for (int pass = 0; pass < 2; ++pass) {
    foreach auto v in ((-1, 1, 1.5, "1", NOTHING, True, 2n, {}, (1,))) {
        printf("cmp_any(%y): %s\n", v, cmp_any(v, 3));
    }
    printf("cmp_typed: %s\n", cmp_typed(1, 0.5, "1", 3));
    printf("cmp_typed nan: %s\n", cmp_typed(1, @nan@, "1", 3));
    for (int op = 0; op < 11; ++op) {
        printf("cmp_raise(%d) iso euro: %s\n", op, cmp_raise(iso, euro, op));
        printf("cmp_raise(%d) euro iso: %s\n", op, cmp_raise(euro, iso, op));
        printf("cmp_raise(%d) nan 1: %s\n", op, cmp_raise(@nan@, 1, op));
        printf("cmp_raise(%d) 1 2: %s\n", op, cmp_raise(1, 2, op));
        printf("cmp_raise(%d) 1 nan: %s\n", op, cmp_raise(1, @nan@, op));
        printf("cmp_raise(%d) abc euro: %s\n", op, cmp_raise("abc", euro, op));
    }
    printf("cmp_float(1.0): %s\n", cmp_float(1.0, 3, False));
    printf("cmp_float(1.0) right: %s\n", cmp_float(1.0, 3, True));
    printf("cmp_float(nan): %s\n", cmp_float(@nan@, 3, False));
    printf("cmp_float(nan) right: %s\n", cmp_float(@nan@, 3, True));
    printf("key_typed: %d\n", key_typed(<T>{"e": 4}, 3));
    printf("key_optional(T): %s\n", key_optional(<T>{}));
    printf("key_optional(nothing): %s\n", key_optional());
    hash<string, auto> bases = {
        "T": <T>{"e": 3},
        "hash": {"e": 5, "m": 6},
        "C": new C(),
        "deleted": deleted,
        "G": new G(),
        "nothing": NOTHING,
        "int": 1,
        "string": "str",
    };
    foreach hash<auto> b in (bases.pairIterator()) {
        for (int op = 0; op < 7; ++op) {
            printf("key_auto(%s, %d): %s\n", b.key, op, key_auto(b.value, op));
        }
    }
    printf("cmp_elided_invoke: %d %d %d\n", cmp_elided_invoke(2, 1, 2), cmp_elided_invoke(NOTHING, 1, 1),
        cmp_elided_invoke(2, iso, euro));
    printf("key_object: %s\n", key_object(False));
    printf("key_object deleted: %s\n", key_object(True));
}
