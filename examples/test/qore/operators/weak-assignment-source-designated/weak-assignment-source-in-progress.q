#!/usr/bin/env qore
# Copyright 2026 Qore Technologies, s.r.o.

# debug-builtin-guard: weak-assignment-source-designated.qtest runs this program only with a debug build

# a weak assignment in another thread that holds its source and has not decided yet makes no weak reference: the value
# of a call, which nothing else designates, is copied (qore#9670)

%modern
%allow-weak-references

our auto g;
our hash<auto> source;

auto sub get_g() {
    return g;
}

#! makes a list or a hash that is not a constant of the program
auto sub make(string type) {
    if (type == "list") {
        list<auto> l = (1, 2);
        l += 3;
        return l;
    }
    hash<auto> h = {"a": 1};
    h.b = 2;
    return h;
}

sub test(string type, bool before) {
    g = make(type);
    if (before) {
        auto w0 := g;
        remove w0;
    }
    # another holder, which found no weak reference
    auto other = g;
    # the source of the other thread's weak assignment shares the container
    source = {"v": g};

    Counter reached(1);
    Counter release(1);
    Counter done(1);
    call_function("dbg_hold_weak_source_copy", type, reached, release);
    background sub () {
        on_exit {
            # nothing was held: the main thread must not wait
            if (call_function("dbg_hold_weak_source_copy_disarm")) {
                printf("%s: not held\n", type);
                reached.dec();
            }
            done.dec();
        }
        auto w := source.v;
    }();
    reached.waitForZero();

    auto w := get_g();
    release.dec();
    done.waitForZero();

    string res = "written";
    try {
        if (type == "list") {
            push w, 9;
        } else {
            w.x = 9;
        }
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    printf("%s, designated before %y: %s: %y %y %y\n", type, before, res, g, other, source.v);
}

foreach string type in ("list", "hash") {
    foreach bool before in (False, True) {
        test(type, before);
    }
}
