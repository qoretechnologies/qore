#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The source of a weak assignment that no variable decides on: the value of a call, or the rest of a path that an
# lvalue cannot take.  The weak reference designates the container that something else holds only if another weak
# reference designates it at that time; that one did before is not enough: the assignment then takes a copy, as for a
# container that no weak reference has ever designated (qore#9670).  The source that a variable holds is designated as
# it is in each case.

%modern
%allow-weak-references

class Holder {
    public {
        list<auto> l = (1, 2);
        hash<auto> h = {"a": 1};
    }

    private {
        list<auto> pl = (1, 2);
        hash<auto> ph = {"a": 1};
        bool keep = True;
        auto w1;
        auto w2;
    }

    constructor() {
        # containers of this object, not literals of the program
        l += 3;
        h.b = 2;
        pl += 3;
        ph.b = 2;
    }

    #! an lvalue path cannot take a member that this method gives
    auto memberGate(string m) {
        switch (m) {
            case "gl": return pl;
            case "gh": return ph;
        }
        return NOTHING;
    }

    list<auto> getList() { return l; }
    hash<auto> getHash() { return h; }
    list<auto> gatedList() { return pl; }
    hash<auto> gatedHash() { return ph; }

    #! makes weak references to the containers, and releases them again with "before"
    designate(string when) {
        if (when == "never") {
            return;
        }
        w1 := l;
        w2 := h;
        if (when == "before") {
            remove w1;
            remove w2;
        }
    }

    designateGated(string when) {
        if (when == "never") {
            return;
        }
        w1 := pl;
        w2 := ph;
        if (when == "before") {
            remove w1;
            remove w2;
        }
    }
}

const When = ("never", "before", "now");

#! the value of a call: the change is made in the statement, in which the value lives
sub values_of_calls() {
    foreach string when in (When) {
        Holder o();
        o.designate(when);
        auto wl;
        auto wh;
        list<auto> seen = ((wl := o.getList()).size(), (push wl, 9).size(), sprintf("%y", wl));
        printf("call, %s: list held: %y, given: %s\n", when, o.l, seen[2]);
        seen = ((wh := o.getHash()).size(), (wh.x = 9), sprintf("%y", wh));
        printf("call, %s: hash held: %y, given: %s\n", when, o.h, seen[2]);
        printf("call, %s: after the statement: %y %y\n", when, wl, wh);
    }
}

#! the rest of a path after a member that a method gives
sub rests_of_paths() {
    foreach string when in (When) {
        Holder o();
        o.designateGated(when);
        auto wl;
        auto wh;
        list<auto> seen = ((wl := o.gl).size(), (push wl, 9).size(), sprintf("%y", wl));
        printf("path, %s: list held: %y, given: %s\n", when, o.gatedList(), seen[2]);
        seen = ((wh := o.gh).size(), (wh.x = 9), sprintf("%y", wh));
        printf("path, %s: hash held: %y, given: %s\n", when, o.gatedHash(), seen[2]);
        printf("path, %s: after the statement: %y %y\n", when, wl, wh);
    }
}

#! what an lvalue holds is designated as it is, also if the only weak reference to it was released
sub lvalues() {
    foreach string when in (When) {
        Holder o();
        o.designate(when);
        hash<auto> local = {"l": o.l + 4, "h": o.h + {"c": 3}};
        auto k;
        if (when != "never") {
            k := local.l;
        }
        if (when == "before") {
            remove k;
        }
        auto wl;
        auto wh;
        wl := o.l;
        push wl, 9;
        wh := o.h;
        wh.x = 9;
        printf("member, %s: held: %y %y\n", when, o.l, o.h);
        wl := local.l;
        push wl, 9;
        wh := local.h;
        wh.x = 9;
        printf("local, %s: held: %y\n", when, local);
    }
}

#! makes a weak reference in a local variable, which the end of the call releases
sub designate_locally(Holder o) {
    auto w := o.l;
    if (w.size() != 3) {
        throw "ERROR";
    }
}

#! a weak reference is released where its variable ends in each execution mode: none designates the list any more
sub released_weak_references() {
    foreach string how in ("call", "block", "loop", "assignment") {
        Holder o();
        auto other;
        switch (how) {
            case "call":
                designate_locally(o);
                break;
            case "block": {
                auto w := o.l;
                other = w.size();
                break;
            }
            case "loop":
                foreach int i in (1, 2) {
                    auto w := o.l;
                    other = w.size() + i;
                }
                break;
            case "assignment":
                other := o.l;
                other = 1;
                break;
        }
        auto wl;
        list<auto> seen = ((wl := o.getList()).size(), (push wl, 9).size(), sprintf("%y", wl));
        printf("released, %s: list held: %y, given: %s\n", how, o.l, seen[2]);
    }
}

# run more than once: the functions are then called in their compiled form
foreach int run in (1, 2, 3) {
    printf("run %d\n", run);
    values_of_calls();
    rests_of_paths();
    lvalues();
    released_weak_references();
}
