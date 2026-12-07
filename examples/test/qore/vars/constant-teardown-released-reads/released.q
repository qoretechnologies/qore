#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# a destructor run when the values of the constants are released at the teardown of the Program reads constants
# whose values were released: it must get no value, and the initializer of a constant that was never read must not
# run then (qore#8741); constant-teardown-released-reads.qtest runs it in every execution mode and as AOT executables,
# also with the initialization of the constants deferred to their first read, which leaves the constants that this
# script never reads before its teardown uninitialized

%modern

# returns its argument and prints that the initializer of the constant ran
string sub init_pending(string name) {
    printf("init: %s\n", name);
    return name;
}

# returns the value of Base and prints that its initializer ran
hash<auto> sub init_base() {
    printf("init: Base\n");
    return {
        "driver": {
            "oracle": {
                "native_type": "date",
            },
        },
    };
}

# constants that the script reads only at its teardown
const Pending = init_pending("Pending");
const Base = init_base();

# reads Base through a constant path reference, which AOT code holds when it was compiled with a reference into the
# value of a constant whose initializer had not run yet (the debug hook makes one; a release build has none)
auto sub read_base_path() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        return "no debug hook";
    }
    return call_function("dbg_read_constant_path", "Base", ("driver", "oracle", "native_type"));
}

# converts Pending to a string in both ways through a reference that AOT code holds to a constant that was not
# initialized yet (the debug hook makes one; a release build has none)
auto sub read_as_strings() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        return "no debug hook";
    }
    return call_function("dbg_read_constant_as_strings", "Pending");
}

# reads the constants when its destructor runs
class Reader {
    destructor() {
        printf("teardown: constant %y, as a string \"%s\", path %y, reference as strings %y\n", Pending, Pending,
            read_base_path(), read_as_strings());
    }
}

# the queue is held by the constant and by the global variable, so it is not an object that only the constants hold:
# it is released with the constants' values, after the variables, and with it the reader
const Q = new Queue();
our Queue QueueRef = Q;
Q.push(new Reader());
printf("main done\n");
