# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads members of list elements that are weak references to a hash while another thread releases every other reference
# to that hash: the read releases the last one, so that the destructor of an object in the hash runs in the reading
# thread, and its exception is raised in the expression (qore#9995).  The reading thread is held with a debug hook when
# it has its reference to the hash, which needs a library debug build.  Prints a line for each form, which
# list-weak-hash-members-last-read.qtest checks
%modern
%allow-weak-references

hashdecl Item {
    auto n = 5;
    auto m = 6;
    int i = 7;
    *object o;
}

class Holder {
    public {
        *hash<auto> any;
        *hash<Item> item;
    }
}

#! the thread in which the last destructor ran
our int destructor_tid = 0;
#! 0 once a hash was read through a weak reference after that destructor had run
our Counter next_read(1);
#! is always zero: a hook that waits for it holds nobody
our Counter open_gate();

class RaisesInDestructor {
    destructor() {
        destructor_tid = gettid();
        # shows whether the reader goes on to the next element, and holds nobody
        next_read = new Counter(1);
        call_function("dbg_hold_weak_hash_read", "hash", next_read, open_gate);
        throw "DESTRUCTOR-ERROR", "raised by a destructor";
    }
}

class Source {
    list<hash<string, int>> get() {
        return ();
    }
}

# the override has no declared type, so the values can have any type
class OtherSource inherits Source {
    public {
        list<auto> l;
    }

    constructor(list<auto> l) {
        self.l = l;
    }

    auto get() {
        return l;
    }
}

auto sub int_map(Source s) {
    return map $1.n, s.get();
}

auto sub int_add(Source s) {
    return map $1.n + 3, s.get();
}

auto sub int_multiply(Source s) {
    return map $1.n * 2, s.get();
}

auto sub any_map(list<hash<auto>> l) {
    return map $1.n, l;
}

auto sub any_add(list<hash<auto>> l) {
    return map $1.n + 3, l;
}

auto sub item_add(list<hash<Item>> l) {
    return map $1.i + 3, l;
}

auto sub item_multiply(list<hash<Item>> l) {
    return map $1.i * 2, l;
}

# the exception is raised in the code of a try block of the same function
auto sub int_map_try(Source s) {
    try {
        return map $1.n, s.get();
    } catch (hash<ExceptionInfo> ex) {
        return "in the function: " + ex.err;
    }
}

auto sub int_add_try(Source s) {
    try {
        return map $1.n + 3, s.get();
    } catch (hash<ExceptionInfo> ex) {
        return "in the function: " + ex.err;
    }
}

auto sub int_multiply_try(Source s) {
    try {
        return map $1.n * 2, s.get();
    } catch (hash<ExceptionInfo> ex) {
        return "in the function: " + ex.err;
    }
}

auto sub item_add_try(list<hash<Item>> l) {
    try {
        return map $1.i + 3, l;
    } catch (hash<ExceptionInfo> ex) {
        return "in the function: " + ex.err;
    }
}

auto sub item_multiply_try(list<hash<Item>> l) {
    try {
        return map $1.i * 2, l;
    } catch (hash<ExceptionInfo> ex) {
        return "in the function: " + ex.err;
    }
}

const SourceForms = {
    "int_map": \int_map(),
    "int_add": \int_add(),
    "int_multiply": \int_multiply(),
    "int_map_try": \int_map_try(),
    "int_add_try": \int_add_try(),
    "int_multiply_try": \int_multiply_try(),
};

const AnyForms = {
    "any_map": \any_map(),
    "any_add": \any_add(),
};

const ItemForms = {
    "item_add": \item_add(),
    "item_multiply": \item_multiply(),
    "item_add_try": \item_add_try(),
    "item_multiply_try": \item_multiply_try(),
};

#! reads a list with two weak references to hashes: the owner of the first one releases it during the read
sub row(string name, code form, bool item) {
    Holder first();
    Holder second();
    auto arg;
    if (item) {
        first.item = <Item>{"o": new RaisesInDestructor()};
        second.item = <Item>{};
        list<hash<Item>> l = ();
        l[0] := first.item;
        l[1] := second.item;
        arg = l;
    } else {
        first.any = {"n": 5, "o": new RaisesInDestructor()};
        second.any = {"n": 5};
        list<hash<auto>> l = ();
        l[0] := first.any;
        l[1] := second.any;
        arg = SourceForms{name} ? new OtherSource(l) : l;
    }
    printf("%s: before: %y", name, form(arg));
    destructor_tid = 0;
    Counter held(1);
    Counter release(1);
    Counter done(1);
    call_function("dbg_hold_weak_hash_read", "hash", held, release);
    background sub () {
        on_exit done.dec();
        held.waitForZero();
        remove first.item;
        remove first.any;
        release.dec();
    }();
    string result;
    try {
        auto v = form(arg);
        result = v.typeCode() == NT_STRING ? v : sprintf("%y", v);
    } catch (hash<ExceptionInfo> ex) {
        result = "from the function: " + ex.err;
    }
    done.waitForZero();
    # this also uses up the hook that the destructor set
    bool stopped = next_read.getCount() == 1;
    printf(", last: %s, destructor in the reader: %y, stopped there: %y, after: %y\n", result,
        destructor_tid == gettid(), stopped, form(arg));
}

if (Option::HAVE_LIBRARY_DEBUGGING) {
    map row($1.key, $1.value, False), SourceForms.pairIterator();
    map row($1.key, $1.value, False), AnyForms.pairIterator();
    map row($1.key, $1.value, True), ItemForms.pairIterator();
}
