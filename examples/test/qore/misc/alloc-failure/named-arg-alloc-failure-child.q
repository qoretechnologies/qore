#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# run by named-arg-alloc-failure.qtest: makes each allocation of a string's or a list's storage in a call of builtin
# code with named arguments fail in turn (dbg_fail_allocation(), debug builds only), and prints whether each failure
# raised MEMORY-ALLOCATION-ERROR and whether the objects given as arguments were all released; usage:
# named-arg-alloc-failure-child.q

%modern

%exec-class NamedArgAllocFailureChild

#! counts the objects created and destroyed
class Counted {
    public {
        static int created = 0;
        static int destroyed = 0;
    }

    constructor() {
        ++created;
    }

    destructor() {
        ++destroyed;
    }

    noop() {
    }
}

class NamedArgAllocFailureChild {
    public {
        #! the most failure points that a sweep tries; a sweep ends with the first call that does not fail
        const MaxPoints = 200;
    }

    constructor() {
        # the calls are made once before the sweeps, so that what they create once (caches, types) is not counted
        foreach string name in (("method", "method-object", "function", "function-object", "pseudo")) {
            call(name, 0);
        }
        foreach string name in (("method", "method-object", "function", "function-object", "pseudo")) {
            sweep(name);
        }
    }

    #! makes the call of the scenario with the \a n th allocation of a string's or a list's storage in it failing (0:
    #! none)
    static call(string name, int n) {
        switch (name) {
            # a builtin method with named arguments, one of them a string literal (qore#8009)
            case "method": {
                Dir d();
                # the call allocates for each entry of the directory; the current directory can have any number of them
                d.chdir(get_script_dir());
                arm(n);
                d.listNames(regex: "^no-such-entry", regex_options: 0);
                break;
            }
            # a builtin method with named arguments, one of them a new object
            case "method-object": {
                Channel ch(1);
                arm(n);
                ch.trySend(value: new Counted());
                break;
            }
            # a builtin function with a named argument, a string literal
            case "function": {
                arm(n);
                hash<auto> h = parse_datasource(datasource: "pgsql:user/pass@db");
                remove h;
                break;
            }
            # a builtin function with a named argument, a new object
            case "function-object": {
                arm(n);
                call_object_method_args(object_value: new Counted(), method: "noop");
                break;
            }
            # a builtin pseudo-method with named arguments, one of them a string literal
            case "pseudo": {
                binary b = binary("abcabc");
                arm(n);
                b.find(pattern: "ca", byte_offset: 1);
                break;
            }
        }
    }

    #! fails each allocation of the call in turn until the call does not fail
    /** a failure that the call handled itself and that it completed after would end the sweep there; the builtin
        code of the scenarios handles none
    */
    static sweep(string name) {
        int created = Counted::created;
        int destroyed = Counted::destroyed;
        int failed = 0;
        int other = 0;
        bool done = False;
        for (int n = 1; n <= MaxPoints; ++n) {
            try {
                call(name, n);
                done = True;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "MEMORY-ALLOCATION-ERROR") {
                    ++failed;
                } else {
                    ++other;
                    printf("%s: %d: %s: %s\n", name, n, ex.err, ex.desc);
                }
            }
            # a failure point after the allocations of the call is reached in the disarming call, which then has
            # nothing left to disarm
            try {
                disarm();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "MEMORY-ALLOCATION-ERROR") {
                    rethrow;
                }
            }
            if (done) {
                break;
            }
        }
        printf("%s: failed: %y\n", name, failed > 0);
        printf("%s: completed: %y\n", name, done);
        printf("%s: other errors: %d\n", name, other);
        # the scenarios with string literal arguments create no objects: valgrind shows a literal that is not
        # released
        if (Counted::created != created) {
            printf("%s: balanced: %y\n", name, Counted::created - created == Counted::destroyed - destroyed);
        }
    }

    #! makes the \a n th allocation of a string's or a list's storage that follows in this thread fail; 0: none
    static arm(int n) {
        if (n) {
            call_function("dbg_fail_allocation", n, 0);
        }
    }

    static disarm() {
        call_function("dbg_fail_allocation", 0, 0);
    }
}
