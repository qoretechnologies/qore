#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references

# += on an untyped local that native code reads from the runtime stack: a top-level local, also in a function, and a local
# that was assigned weakly or copied by a store.  If it holds a reference, the referenced lvalue is read only as part of
# the change: a read before the change calls memberGate() (qore#9670)

class GatedMembers {
    public {
        int calls = 0;
        auto value;
        hash<auto> h = {"a": 1, "z": "x"};
    }

    auto memberGate(string m) {
        ++calls;
        return NOTHING;
    }
}

GatedMembers g();
string err;

# += at the top level, in a try block
auto t1 = \g.missing;
any t2 = \g.missing;
auto! t3 = \g.missing;
foreach auto v in (2, 1.5, "x", (1, 2), {"a": 1}, <0a>, 2n) {
    err = "";
    # twice: the second operation finds the reference in the local
    for (int i = 0; i < 2; ++i) {
        try {
            t1 += v;
        } catch (hash<ExceptionInfo> ex) {
            err += ex.err + " ";
        }
        try {
            t2 += v;
        } catch (hash<ExceptionInfo> ex) {
            err += ex.err + " ";
        }
        try {
            t3 += v;
        } catch (hash<ExceptionInfo> ex) {
            err += ex.err + " ";
        }
    }
    printf("top %s: %s%d calls\n", v.type(), err, g.calls);
}

# the value of the operation
auto value = "unchanged";
try {
    value = (t1 += 1);
} catch (hash<ExceptionInfo> ex) {
    printf("value: %s, %y, %d calls\n", ex.err, value, g.calls);
}
try {
    value = (t2 += 1);
} catch (hash<ExceptionInfo> ex) {
    printf("any value: %s, %y, %d calls\n", ex.err, value, g.calls);
}

# top-level locals changed by a function
sub addTop(auto v) {
    t1 += v;
}

string sub addTopTry(auto v) {
    try {
        t2 += v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

foreach auto v in (2, "x", (1, 2), {"a": 1}) {
    err = "no exception";
    try {
        addTop(v);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    printf("function %s: %s, %s, %d calls\n", v.type(), err, addTopTry(v), g.calls);
}

# a top-level local that only a function gives a reference
auto given = 1;

sub give() {
    given = \g.missing;
}

given += 1;
printf("given: %y\n", given);
give();
try {
    given += 1;
    printf("given: no exception\n");
} catch (hash<ExceptionInfo> ex) {
    printf("given: %s, %d calls\n", ex.err, g.calls);
}

# a local that was assigned weakly before it is given the reference
hash<auto> strong = {"a": 1, "z": "x"};
auto w := strong;
w += {"b": 2};
printf("weak: %y, %y\n", w, strong);
w = \g.missing;
try {
    w += {"b": 2};
    printf("weak: no exception\n");
} catch (hash<ExceptionInfo> ex) {
    printf("weak: %s, %d calls\n", ex.err, g.calls);
}

list<auto> sub weakLocal(GatedMembers m, auto v) {
    hash<auto> s = {"a": 1, "z": "x"};
    list<auto> rv = ();
    # the local holds a weak reference in one round, a reference in the next one and a weak reference again
    foreach int i in (xrange(3)) {
        auto l := s;
        if (i == 1) {
            l = \m.missing;
        }
        try {
            l += v;
            rv += l.b;
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err;
        }
    }
    return rv + (s, m.calls);
}

printf("weak local: %y\n", weakLocal(new GatedMembers(), {"b": 2}));

# a local whose container was copied by a store
auto c = {"a": 1, "z": "x"};
auto copy = c;
c.b = 2;
c += {"c": 3};
printf("copied: %y, %y\n", c, copy);
c = \g.missing;
try {
    c += {"b": 2};
    printf("copied: no exception\n");
} catch (hash<ExceptionInfo> ex) {
    printf("copied: %s, %d calls\n", ex.err, g.calls);
}

list<auto> sub copiedLocal(GatedMembers m, auto v) {
    auto l = {"a": 1, "z": "x"};
    auto other = l;
    l.b = 2;
    l += v;
    auto first = l;
    l = \m.missing;
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return (first, other, ex.err, m.calls);
    }
    return (first, other, "no exception", m.calls);
}

printf("copied local: %y\n", copiedLocal(new GatedMembers(), {"c": 3}));

# the change is made once, on the referenced lvalue, outside a try block
auto rv = \g.value;
rv += 1;
rv += 2;
printf("changed: %y, %y, %d calls\n", g.value, rv, g.calls);
any rh = \g.h;
rh += {"b": 2};
printf("changed: %y, %y, %d calls\n", g.h, rh += {"c": 3}, g.calls);

# a list that the referenced variable holds alone is changed in place: a weak reference to it sees the change
list<auto> owner = (1, "a");
auto observer := owner;
auto ro = \owner;
foreach int i in (xrange(3)) {
    ro += i;
}
printf("in place: %y, %y\n", owner, observer);

# so is one that a top-level local holds
auto own = (1, "a");
auto own_observer := own;
own += 2;
own += 3;
printf("own: %y, %y\n", own, own_observer);
