#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# try statements whose statements hold temporaries (objects that print their release, strings, containers) when an
# exception leaves them, as when they complete (see EmptySlotReleaseRemoval.qtest)

%modern

class Tracked {
    private {
        string name;
    }

    constructor(string n) {
        name = n;
    }

    destructor() {
        printf("  release %s\n", name);
    }

    string get() {
        return name;
    }
}

sub thrower(string arg) {
    throw "TEMP", "thrown", arg;
}

string sub raise_if(int i, string s) {
    if (i % 2) {
        thrower(s);
    }
    return s;
}

sub use(string a, list<auto> l, hash<auto> h) {
    printf("  use %s %d %d\n", a, l.size(), h.size());
}

#! takes its arguments and raises: the temporaries given to it are released when the exception leaves the statement
sub use_raise(string a, list<auto> l) {
    throw "USE", a, l.size();
}

#! temporaries of the try block when its statements raise or complete, and of the catch block
sub try_temps(int i) {
    try {
        # the list and the hash hold objects, which a container not released would keep
        use((new Tracked("a" + i)).get() + raise_if(i, "x" + i), (new Tracked("b" + i), "c"),
            {"k": new Tracked("d" + i)});
        printf("  completed %d\n", i);
    } catch (hash<ExceptionInfo> ex) {
        printf("  caught %s/%s/%y\n", ex.err, ex.desc, ex.arg);
        use((new Tracked("e" + i)).get(), (ex.err, new Tracked("e" + i + "l")), {"arg": ex.arg});
    }
}

#! a try statement in a try statement: the exception of the inner catch block leaves the temporaries of both blocks
sub nested_temps(int i) {
    try {
        try {
            use((new Tracked("f" + i)).get() + raise_if(i, "y" + i), (), {});
        } catch (hash<ExceptionInfo> ex) {
            use((new Tracked("g" + i)).get() + raise_if(i, ex.arg), (), {});
        }
        printf("  inner completed %d\n", i);
    } catch (hash<ExceptionInfo> ex) {
        printf("  outer caught %s/%y\n", ex.err, ex.arg);
    }
}

#! a try statement in a loop: the slots that an iteration empties are filled again by the next one, whose exits release
#! them again
sub loop_temps(int n) {
    for (int i = 0; i < n; ++i) {
        try {
            use((new Tracked("h" + i)).get() + raise_if(i, "z" + i), (new Tracked("j" + i),), {});
        } catch (hash<ExceptionInfo> ex) {
            printf("  loop caught %y\n", ex.arg);
        }
    }
}

#! a call that takes its temporary arguments over and raises
sub consume_raise(int i) {
    try {
        use_raise((new Tracked("m" + i)).get(), (new Tracked("n" + i), "x"));
    } catch (hash<ExceptionInfo> ex) {
        printf("  consume caught %s/%s/%y\n", ex.err, ex.desc, ex.arg);
    }
}

printf("loop_temps(4):\n");
loop_temps(4);
for (int i = 0; i < 2; ++i) {
    printf("consume_raise(%d):\n", i);
    consume_raise(i);
}
for (int i = 0; i < 4; ++i) {
    printf("try_temps(%d):\n", i);
    try_temps(i);
    printf("nested_temps(%d):\n", i);
    nested_temps(i);
}
