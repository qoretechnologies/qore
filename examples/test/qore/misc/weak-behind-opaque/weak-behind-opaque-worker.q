#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# one row of weak-behind-opaque.qtest: the name of the way in which the container comes to lie behind an opaque
# reference is the argument

%modern
%allow-weak-references
%allow-opaque-references

#! the value that holds an opaque reference
our hash<auto> table;
#! the weak reference to the list behind the opaque reference
our auto weak;
#! a list that a weak reference designates and no opaque reference reaches
our list<auto!> kept;

#! returns a list of any values: an opaque reference needs a value whose type the lvalue keeps
list<auto!> sub any_list(list<auto!> l) {
    return l;
}

#! returns a hash of any values
hash<auto!> sub any_hash(hash<auto!> h) {
    return h;
}

#! returns a hash that holds a list that the global weak reference designates
hash<auto!> sub entry_with_target() {
    hash<auto!> e = {"l": (1, 2)};
    weak := e.l;
    return e;
}

#! changes variables through references that an opaque reference holds: the variables are not behind it
sub change_through_references() {
    int i;
    float f;
    list<auto!> l = (1, 2);
    auto w := l;
    hash<auto> h;
    h.a @= any_hash({"i": \i, "f": \f, "l": \l});
    # values that a variable stores natively and a value holds in a node of its own
    h.a.i = 1 << 60;
    h.a.f = -3e307;
    push h.a.l, 3;
    printf("references: %y %y %y %y\n", i, f < 0.0, l, w);
}

#! stores a value that holds the target in a parameter; returns what the parameter holds
hash<auto> sub store_in_parameter(hash<auto> h) {
    h.e = entry_with_target();
    save_thread_data("local", (h, 1));
    return h;
}

#! sets the table and the weak reference; returns True if the way is known
bool sub set_table(string way) {
    switch (way) {
        # nothing behind the opaque references was the target of a weak reference
        case "plain": {
            kept = (1, 2);
            weak := kept;
            table.a @= any_hash({"l": (1, 2)});
            table.b @= any_list((1, 2));
            table.a.n = 1;
            push table.b, 3;
            table.a.h = {"l": (3, 4)};
            change_through_references();
            return True;
        }
        # the weak reference is made through the opaque reference
        case "list-entry": {
            table.a @= any_list((1, 2));
            weak := table.a;
            return True;
        }
        case "hash-entry": {
            table.a @= any_hash({"l": (1, 2)});
            weak := table.a.l;
            return True;
        }
        case "nested-twice": {
            hash<auto> inner;
            inner.b @= any_hash({"l": (1, 2)});
            table.a @= inner;
            remove inner;
            weak := table.a.b.l;
            return True;
        }
        # the opaque reference is made to a value that holds the target
        case "assigned": {
            table.a @= entry_with_target();
            return True;
        }
        # an operation on an lvalue behind the opaque reference stores a value that holds the target
        case "member": {
            table.a @= any_hash({"n": 1});
            table.a.e = entry_with_target();
            return True;
        }
        case "push": {
            table.a @= any_list((1,));
            push table.a, entry_with_target();
            return True;
        }
        case "unshift": {
            table.a @= any_list((1,));
            unshift table.a, entry_with_target();
            return True;
        }
        case "splice": {
            table.a @= any_list((1, 2));
            splice table.a, 1, 1, (entry_with_target(),);
            return True;
        }
        case "plus-equals-list": {
            table.a @= any_list((1,));
            table.a += (entry_with_target(),);
            return True;
        }
        case "plus-equals-hash": {
            table.a @= any_hash({"n": 1});
            table.a += {"e": entry_with_target()};
            return True;
        }
        # a push in a loop, through a local variable
        case "push-local": {
            hash<auto> h;
            h.a @= any_list((1,));
            for (int i = 0; i < 3; ++i) {
                push h.a, i == 1 ? entry_with_target() : {"n": i};
            }
            table = h;
            return True;
        }
        # an element of a local variable that is assigned with an opaque reference: the variable itself holds its
        # value as an ordinary one
        case "local-key": {
            hash<auto> h @= any_hash({"n": 1});
            h.e = entry_with_target();
            save_thread_data("local", (h, 1));
            table = h;
            return True;
        }
        case "local-dynamic-key": {
            string key = "e";
            hash<auto> h @= any_hash({"n": 1});
            h{key} = entry_with_target();
            save_thread_data("local", (h, 1));
            table = h;
            return True;
        }
        case "local-index": {
            list<auto> l @= any_list((1, 2));
            l[1] = entry_with_target();
            save_thread_data("local", (l, 1));
            table.a = l;
            return True;
        }
        # the same for a parameter that gets the value of an opaque reference
        case "parameter": {
            hash<auto> h;
            h.a @= any_hash({"n": 1});
            table = store_in_parameter(remove h.a);
            return True;
        }
        # a local variable that gets the list of an opaque reference and is then its only holder: the IR interpreter
        # keeps the list as an opaque reference held it, and a push stores in it
        case "push-moved": {
            hash<auto> h;
            h.a @= any_list((1,));
            list<auto> l = h.a;
            remove h.a;
            push l, entry_with_target();
            save_thread_data("local", (l, 1));
            table.a = l;
            return True;
        }
        # the table is reached through a weak reference itself
        case "weak-step": {
            table.a @= any_list((1,));
            auto w := table;
            push w.a, entry_with_target();
            return True;
        }
        # more values than an operation looks at: it is noted without a target (see "many" in the test)
        case "many": {
            kept = (1, 2);
            weak := kept;
            object obj = new Mutex();
            table.a @= any_list(());
            for (int i = 0; i < 1100; ++i) {
                push table.a, obj;
            }
            printf("size: %d\n", table.a.size());
            return True;
        }
        # the change copies a list that something else holds too
        case "copied": {
            list<auto!> l = (1,);
            table.a @= l;
            push table.a, entry_with_target();
            printf("other: %y\n", l);
            return True;
        }
    }
    return False;
}

sub main() {
    string way = ARGV[0];
    if (!set_table(way)) {
        throw "WORKER-ERROR", sprintf("unknown way %y", way);
    }
    if (way == "many") {
        print_noted();
        return;
    }
    hash<auto> same = table;
    same.other = 1;
    printf("table: %y\n", table);
    # a builtin function stores its argument
    save_thread_data("value", table);
    save_thread_data("copy", same);
    save_thread_data("entry", table.a);
    save_thread_data("list", (table, 1));
    weak[0] = 99;
    printf("changed: %y\n", table);
    foreach string key in ("value", "copy", "entry", "list") {
        printf("%s: %y\n", key, get_thread_data(key));
    }
    if (exists get_thread_data("local")) {
        printf("local: %y\n", get_thread_data("local"));
        return;
    }
    print_noted();
}

#! prints whether the library noted a target of a weak reference behind an opaque reference
sub print_noted() {
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        printf("noted: %y\n", call_function("dbg_weak_behind_opaque"));
    }
}

main();
