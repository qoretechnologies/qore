# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# A scenario of dgc-deleted-member-orphans.qtest, run in a child process in each execution mode: the teardown of the
# Program deletes the target of an opaque reference that is a member of a recursive set (see "Opaque references" in
# design/dgc.md).  x holds itself through an opaque reference, a cycle that only the teardown breaks; a and b form a
# cycle through a hash that x holds as well, and a references x.  When the teardown deletes x, releasing x's members
# releases only its reference to the hash, so the cycle of a and b must be rechecked to be collected.  Each destructor
# prints its node's name; all three must be printed.

%modern
%allow-opaque-references

class Node {
    public {
        string name;
        *object x;
        *hash<auto> h;
        *object a;
        *object self_ref;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        printf("destroyed %s\n", name);
        flush();
    }
}

sub build() {
    Node x("x");
    # only the teardown of the Program breaks this cycle
    x.self_ref @= x;
    Node a("a");
    Node b("b");
    b.a = a;
    a.h = {"b": b};
    a.x = x;
    x.h = a.h;
}

build();
printf("built\n");
