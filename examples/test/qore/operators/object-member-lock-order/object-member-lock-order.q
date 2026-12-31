#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# operators that change an object held by a member, an element or a variable of another object (qore#9672); prints one
# line for each check that fails and "<n> checks" at the end; the argument selects "locks" (one thread), "threads"
# or "api" (the C++ API; only with a debug build)

%modern
%allow-weak-references
%allow-debugger

class C {
    public {
        auto o;
        auto w;
        auto h = {};
        hash<auto> g = {};
        auto n;
        *hash<auto> e;
        hash<string, int> t = {};
        hash<string, reference<int>> r = {};
        auto l = ();
        auto s;
        auto y = 0;
        auto z = 0;
    }
}

#! an object that is notified when its members are changed
class Notified inherits C {
    public {
        list<string> notes = ();
        *C typed;
    }
    memberNotification(string member) {
        notes += member;
    }
    # a change of the member by the object's own code is not notified
    clear() {
        notes = ();
    }
}

#! an object whose only member is added to another one
class Source {
    public {
        auto y = 5;
    }
}

#! an object whose destructor reads and changes the object that it was made with
class Reader {
    public {
        *Reader typed;
        auto n;
        auto other;
        int destroyed = 0;
        auto of;
    }
    constructor(*Reader of) {
        self.of := of;
    }
    destructor() {
        if (of) {
            of.destroyed += (exists of.n) ? 100 : 1;
        }
    }
}

our C ga();
our C gb();
our C gc();
our auto gv;

int checks = 0;

sub check(string what, auto expected, auto actual) {
    ++checks;
    if (expected !== actual) {
        printf("%s: expected %y, got %y\n", what, expected, actual);
    }
}

#! makes the objects hold each other in a ring
sub link(list<C> objs) {
    foreach C x in (objs) {
        C next = objs[($# + 1) % objs.size()];
        x.o := next;
        x.w := next;
        x.h.q := next;
        x.l[0] := next;
        next.y = 1;
        next.z = 2;
    }
}

# each form changes the object that x holds, or adds that object's members to a hash of x
const Forms = {
    "assignment": sub (C x) { x.o.y = 5; },
    "remove": sub (C x) { remove x.o.y; },
    "remove, value used": sub (C x) { auto v = remove x.o.y; },
    "delete": sub (C x) { delete x.o.y; },
    "remove of a slice": sub (C x) { remove x.o.("y", "z"); },
    "delete of a slice": sub (C x) { delete x.o.("y", "z"); },
    "+= with a hash": sub (C x) { x.o += {"y": 5}; },
    "+= with an object": sub (C x) { x.o += new Source(); },
    "-= with a key": sub (C x) { x.o -= "y"; },
    "-= with a list": sub (C x) { x.o -= ("y", "z"); },
    "weak: remove": sub (C x) { remove x.w.y; },
    "weak: remove of a slice": sub (C x) { remove x.w.("y", "z"); },
    "weak: +=": sub (C x) { x.w += {"y": 5}; },
    "weak: -=": sub (C x) { x.w -= "y"; },
    "weak: -= with a list": sub (C x) { x.w -= ("y", "z"); },
    "hash element: remove": sub (C x) { remove x.h.q.y; },
    "hash element: +=": sub (C x) { x.h.q += {"y": 5}; },
    "hash element: -=": sub (C x) { x.h.q -= "y"; },
    "list element: remove": sub (C x) { remove x.l[0].y; },
    "list element: +=": sub (C x) { x.l[0] += {"y": 5}; },
    "reference: remove": sub (C x) { reference<auto> r = \x.o; remove r.y; },
    "reference: +=": sub (C x) { reference<auto> r = \x.o; r += {"y": 5}; },
    "reference: -=": sub (C x) { reference<auto> r = \x.o; r -= "y"; },
};

# the value of "y" of the changed object after the form, if it is not removed
const Set = ("assignment", "+= with a hash", "+= with an object", "weak: +=", "hash element: +=", "list element: +=",
    "reference: +=");
# the forms that also remove "z"
const Both = ("remove of a slice", "delete of a slice", "-= with a list", "weak: remove of a slice",
    "weak: -= with a list");

#! returns the number of locks taken with another one held by the form, or 0 without the debugging functions
int sub nested(code f) {
    if (!HAVE_LIBRARY_DEBUGGING) {
        f();
        return 0;
    }
    # debug-builtin-guard: returned above without Option::HAVE_LIBRARY_DEBUGGING
    call_function("dbg_lvalue_nested_locks");
    f();
    # debug-builtin-guard: returned above without Option::HAVE_LIBRARY_DEBUGGING
    return call_function("dbg_lvalue_nested_locks");
}

sub locks() {
    # a ring of two and of three objects, and an object that holds itself
    foreach list<C> objs in (((ga, gb), (ga, gb, gc), (ga,))) {
        foreach hash<auto> i in (Forms.pairIterator()) {
            link(objs);
            C target = objs[1 % objs.size()];
            string what = sprintf("%s, %d object(s)", i.key, objs.size());
            code f = i.value;
            check(what + ": locks", 0, nested(sub () { f(objs[0]); }));
            check(what + ": y", inlist(i.key, Set) ? 5 : NOTHING, target.y);
            check(what + ": z", inlist(i.key, Both) ? NOTHING : 2, target.z);
        }
        # the members of an object added to a hash that the other one holds, and to a member without a value
        foreach string member in ("g", "n", "e") {
            link(objs);
            objs[0].g = {};
            remove objs[0].n;
            C src = objs[1 % objs.size()];
            string what = sprintf("%s += object, %d object(s)", member, objs.size());
            check(what + ": locks", 0, nested(sub () {
                if (member == "g") {
                    objs[0].g += src;
                } else if (member == "e") {
                    # the member, whose type is a hash, has no value
                    objs[0].e += src;
                } else {
                    objs[0].n = {};
                    objs[0].n += src;
                }
            }));
            check(what + ": value", (1, 2), (objs[0]{member}.y, objs[0]{member}.z));
            check(what + ": operand", (1, 2), (src.y, src.z));
            objs[0].g = {};
            remove objs[0].("n", "e");
        }
        # the members of an object are checked with the type of the hash's values
        objs[0].t = {};
        Source src();
        check(sprintf("typed hash += object, %d object(s): locks", objs.size()), 0,
            nested(sub () { objs[0].t += src; }));
        check(sprintf("typed hash += object, %d object(s): value", objs.size()), {"y": 5}, objs[0].t);
    }
    # the members of a deleted object can't be read: a member without a value has none afterwards
    {
        Source src();
        Source other = src;
        delete other;
        string err = "none";
        try {
            ga.e += src;
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        check("hash without a value += deleted object: error", "OBJECT-ALREADY-DELETED", err);
        check("hash without a value += deleted object: value", NOTHING, ga.e);
        remove ga.e;
    }
    # a member that holds a reference is bound to the type of the hash's values
    {
        int i = 7;
        Source src();
        src.y = \i;
        check("hash of references += object: locks", 0, nested(sub () { ga.r += src; }));
        ga.r.y = 8;
        check("hash of references += object: value", 8, i);
        ga.r = {};
        remove src.y;
    }
    # a removal through the C++ API QoreTypeSafeReferenceHelper::removeHashObjKey(), with a debug build
    foreach list<C> objs in (((ga, gb), (ga,))) {
        link(objs);
        C target = objs[1 % objs.size()];
        # the C++ API takes no weak reference
        objs[0].s = target;
        on_exit remove objs[0].s;
        auto v;
        string what = sprintf("C++ API, %d object(s)", objs.size());
        check(what + ": locks", 0, nested(sub () {
            # debug-builtin-guard: called only with Option::HAVE_LIBRARY_DEBUGGING
            v = HAVE_LIBRARY_DEBUGGING ? call_function("dbg_ref_remove_key", \objs[0].s, "y") : remove objs[0].s.y;
        }));
        check(what + ": value", 1, v);
        check(what + ": members", (NOTHING, 2), (target.y, target.z));
    }
    # a member that is named twice is removed once, as with a hash: its value is released without the object's lock
    foreach string member in (("typed", "other")) {
        Reader t();
        t{member} = new Reader(t);
        t.n = 3;
        hash<auto> removed = remove t.(member, member, "n", "n");
        check("slice with a key twice: " + member, {"n": 3, member: "Reader"},
            {"n": removed.n, member: removed{member}.className()});
        check("slice with a key twice: gone", (NOTHING, NOTHING), (t{member}, t.n));
        remove removed{member};
        # the destructor of the value read the object that it was removed from
        check("slice with a key twice: destroyed", 1, t.destroyed);
        # the object itself
        t{member} = t;
        removed = remove t.(member, member);
        check("slice with a key twice: itself", True, removed{member} == t);
    }
    # an object in a global variable
    foreach hash<auto> i in ({
        "remove": sub () { remove gv.y; },
        "+=": sub () { gv += {"y": 5}; },
        "-=": sub () { gv -= "y"; },
    }.pairIterator()) {
        gv = ga;
        ga.y = 1;
        check("global " + i.key + ": locks", 0, nested(i.value));
        check("global " + i.key + ": y", i.key == "+=" ? 5 : NOTHING, ga.y);
    }
    remove gv;
}

#! a helper of the C++ API that is used again after it removed a member (QoreTypeSafeReferenceHelper)
/** The helper releases its lock for the removal and resolves the reference again when it is used the next time
*/
sub api() {
    code nothing = sub () {};
    # each use of the helper resolves the reference again if it is the first one after the removal
    # (reset() ends the use of the first reference, whose member is notified then, and starts another)
    foreach hash<auto> i in ({
        "getValue": "object",
        "getType": NT_OBJECT,
        "getTypeName": "object",
        "getReferenceTypeInfo": "auto",
        "getVLock": True,
        "isLocked": True,
        "getUnique": "hash",
        "reset": 0,
        "assign": 0,
        "moveToHashObjKey": 0,
        "close": NOTHING,
    }.pairIterator()) {
        Notified t();
        C o();
        o.y = 1;
        o.z = 2;
        t.s = o;
        t.clear();
        # an object has no unique copy: getUnique() is called for a hash that replaced it after the removal
        bool hash_value = i.key == "getUnique";
        code between = hash_value ? sub () { t.s = {"z": 2}; } : nothing;
        hash<auto> h = reuse(\t.s, "y", between, "z", i.key);
        check("first use: " + i.key, i.value, h.first);
        remove h.first;
        bool integer = inlist(i.key, ("assign", "moveToHashObjKey"));
        check("first use: " + i.key + ": helper", {"removed": 1} + (i.key == "close"
            ? {"valid": False, "locked": False}
            : {"valid": True, "locked": True, "type": integer ? "integer" : hash_value ? "hash" : "object"}
                + (integer ? {} : {"removed2": 2})), h);
        check("first use: " + i.key + ": value", i.key == "assign" ? 7 : hash_value ? {} : o, t.s);
        check("first use: " + i.key + ": notes", hash_value || i.key == "reset" ? ("s", "s") : ("s",),
            t.notes);
    }
    # the helper is valid and locked, a second member can be removed, and the holder is notified once
    {
        Notified t();
        C o();
        o.y = 1;
        o.z = 2;
        t.s = o;
        t.clear();
        hash<auto> h = reuse(\t.s, "y", nothing, "z");
        check("reuse", {"removed": 1, "valid": True, "locked": True, "type": "object", "removed2": 2}, h);
        check("reuse: notes", ("s",), t.notes);
        check("reuse: members", (NOTHING, NOTHING), (o.y, o.z));
    }
    # the value was changed after the removal: the helper has the new one, and the removed value is not lost
    {
        Notified t();
        C o();
        o.y = 1;
        t.s = o;
        C o2();
        o2.y = 3;
        o2.z = 4;
        t.clear();
        hash<auto> h = reuse(\t.s, "y", sub () { t.s = o2; }, "z");
        check("other object", {"removed": 1, "valid": True, "locked": True, "type": "object", "removed2": 4}, h);
        check("other object: members", (3, NOTHING, 0), (o2.y, o2.z, o.z));
        o.y = 1;
        t.s = o;
        h = reuse(\t.s, "y", sub () { t.s = 5; }, "z");
        check("integer", {"removed": 1, "valid": True, "locked": True, "type": "integer"}, h);
        check("integer: value", 5, t.s);
    }
    # the reference cannot be resolved again: the removed value is returned, and no lock is left
    {
        Notified t();
        C mid();
        C o();
        o.y = 1;
        mid.s = o;
        t.typed = mid;
        t.clear();
        hash<auto> h = reuse(\t.typed.s, "y", sub () { remove t.typed; }, "z");
        check("no value on the path", {"removed": 1, "valid": False, "locked": False, "err": "RUNTIME-TYPE-ERROR"}, h);
        check("no value on the path: member", NOTHING, t.typed);
        # the lock of the object is free: another thread writes the member
        Queue q();
        background sub () { t.typed = o; q.push(True); }();
        check("no value on the path: lock", True, q.get(20s));
    }
    {
        C t();
        # the variable of the reference keeps the deleted object
        C same = t;
        C o();
        o.y = 1;
        t.s = o;
        hash<auto> h = reuse(\t.s, "y", sub () { delete same; }, "z");
        check("deleted holder", {"removed": 1, "valid": False, "locked": False, "err": "OBJECT-ALREADY-DELETED"}, h);
    }
}

#! removes a member of the value with the C++ helper, calls the code and uses the helper again
hash<auto> sub reuse(reference<auto> r, string key, code between, string key2, string first = "operator bool") {
    # debug-builtin-guard: the "api" part is run only with Option::HAVE_LIBRARY_DEBUGGING
    return call_function("dbg_ref_remove_key_reuse", \r, key, between, key2, first);
}

sub threads() {
    int n = (ENV.QORE_LOCK_ORDER_ROUNDS ?? "3000").toInt();
    foreach list<C> objs in (((ga, gb), (ga, gb, gc))) {
        foreach hash<auto> i in (Forms.pairIterator()) {
            link(objs);
            code f = i.value;
            Counter ready(objs.size());
            Counter done(objs.size());
            Queue errors();
            foreach C x in (objs) {
                # a closure sees the last value of a loop variable (qore#6636)
                C obj = x;
                background sub () {
                    on_exit done.dec();
                    try {
                        ready.dec();
                        ready.waitForZero();
                        for (int j = 0; j < n; ++j) {
                            f(obj);
                        }
                    } catch (hash<ExceptionInfo> ex) {
                        errors.push(ex.err + ": " + ex.desc);
                    }
                }();
            }
            done.waitForZero();
            check(sprintf("%s, %d threads", i.key, objs.size()), 0, errors.size());
        }
        # each thread uses all forms in turn and starts with another one, so different forms can
        # run at the same time
        link(objs);
        list<code> forms = map $1.value, Forms.pairIterator();
        Counter ready(objs.size());
        Counter done(objs.size());
        Queue errors();
        foreach C x in (objs) {
            # a closure sees the last value of a loop variable (qore#6636)
            C obj = x;
            int first = $# * (forms.size() / objs.size());
            background sub () {
                on_exit done.dec();
                try {
                    ready.dec();
                    ready.waitForZero();
                    for (int j = 0; j < n * 4; ++j) {
                        code f = forms[(first + j) % forms.size()];
                        f(obj);
                    }
                } catch (hash<ExceptionInfo> ex) {
                    errors.push(ex.err + ": " + ex.desc);
                }
            }();
        }
        done.waitForZero();
        check(sprintf("mixed forms, %d threads", objs.size()), 0, errors.size());
    }
}

if (ARGV[0] == "threads") {
    threads();
} else if (ARGV[0] == "api") {
    api();
} else {
    locks();
}
# the objects hold each other: they are released here
foreach C x in ((ga, gb, gc)) {
    x.g = {};
    remove x.("o", "w", "h", "l", "n", "e");
}
printf("%d checks\n", checks);
