# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads members of list elements that are weak references to a hash while that hash is freed: such a hash reads as
# empty (qore#7198, qore#9995).  In the "destructor" rows, the destructor of an object that the hash holds reads the
# list; in the "held" rows, which only a library debug build can run, another thread is held at the start of the free
# with a debug hook.  Prints each result, which list-weak-hash-members.qtest checks
%modern
%allow-weak-references

hashdecl Item {
    auto n = 0;
    auto m = 0;
    int i = 0;
    bool b = False;
    *object first;
    string s = "";
    *object last;
}

class Holder {
    public {
        *hash<string, int> ints;
        *hash<auto> any;
        *hash<Item> item;
    }
}

#! what the destructor of a Reader calls
our *code read;

#! what the last call of read returned
our auto kept;

class Reader {
    private {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        if (!read) {
            return;
        }
        try {
            kept = read();
            printf("%s: %y\n", name, kept);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", name, ex.err);
        }
    }
}

auto sub int_map(list<hash<string, int>> l) {
    return map $1.n, l;
}

auto sub int_add(list<hash<string, int>> l) {
    return map $1.n + 3, l;
}

auto sub int_multiply(list<hash<string, int>> l) {
    return map $1.n * 2, l;
}

auto sub int_hash_map(list<hash<string, int>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub int_select(list<hash<string, int>> l) {
    return select l, $1.n > 0;
}

auto sub int_fold(list<hash<string, int>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub any_map(list<hash<auto>> l) {
    return map $1.n, l;
}

auto sub any_add(list<hash<auto>> l) {
    return map $1.n + 3, l;
}

auto sub any_hash_map(list<hash<auto>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub any_select(list<hash<auto>> l) {
    return select l, $1.n > 0;
}

auto sub any_fold(list<hash<auto>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub item_add(list<hash<Item>> l) {
    return map $1.i + 3, l;
}

auto sub item_multiply(list<hash<Item>> l) {
    return map $1.i * 2, l;
}

auto sub item_hash_map(list<hash<Item>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub item_select(list<hash<Item>> l) {
    return select l, $1.n > 0;
}

auto sub item_truth(list<hash<Item>> l) {
    return map ($1.b ? 1 : 0), l;
}

const IntForms = {
    "int_map": \int_map(),
    "int_add": \int_add(),
    "int_multiply": \int_multiply(),
    "int_hash_map": \int_hash_map(),
    "int_select": \int_select(),
    "int_fold": \int_fold(),
};

const AnyForms = {
    "any_map": \any_map(),
    "any_add": \any_add(),
    "any_hash_map": \any_hash_map(),
    "any_select": \any_select(),
    "any_fold": \any_fold(),
};

const ItemForms = {
    "item_add": \item_add(),
    "item_multiply": \item_multiply(),
    "item_hash_map": \item_hash_map(),
    "item_select": \item_select(),
    "item_truth": \item_truth(),
};

our list<hash<auto>> any_list = ();
our list<hash<Item>> item_list = ();

#! the hash is freed in this thread: the destructors of the first and of the last object in it read the list
sub destructor_rows() {
    foreach hash<auto> i in (AnyForms.pairIterator()) {
        code form = i.value;
        Holder h();
        h.any = {"n": 5, "first": new Reader("first"), "m": 6, "s": "a string", "last": new Reader("last")};
        any_list[0] := h.any;
        printf("destructor %s: before: %d\n", i.key, form(any_list) ? 1 : 0);
        read = auto sub () { return form(any_list); };
        remove h.any;
        read = NOTHING;
        printf("kept: %y, freed: %y\n", kept, form(any_list));
        kept = NOTHING;
    }
    foreach hash<auto> i in (ItemForms.pairIterator()) {
        code form = i.value;
        Holder h();
        h.item = <Item>{"n": 5, "m": 6, "i": 7, "b": True, "first": new Reader("first"), "s": "a string",
            "last": new Reader("last")};
        item_list[0] := h.item;
        printf("destructor %s: before: %d\n", i.key, form(item_list) ? 1 : 0);
        read = auto sub () { return form(item_list); };
        remove h.item;
        read = NOTHING;
        printf("kept: %y, freed: %y\n", kept, form(item_list));
        kept = NOTHING;
    }
}

#! the hash is freed in another thread, which is held at the start of the free while the list is read
sub held_rows() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        return;
    }
    foreach hash<auto> i in (IntForms.pairIterator()) {
        code form = i.value;
        Holder h();
        h.ints = {"n": 5, "m": 6};
        list<hash<string, int>> l = ();
        l[0] := h.ints;
        printf("held %s: before: %y", i.key, form(l));
        Counter held(1);
        Counter release(1);
        Counter done(1);
        call_function("dbg_hold_container_free", "hash", held, release);
        background sub () {
            on_exit done.dec();
            remove h.ints;
        }();
        held.waitForZero();
        auto v;
        {
            on_exit {
                release.dec();
                done.waitForZero();
            }
            v = form(l);
            printf(", during: %y", v);
        }
        printf(", kept: %y, freed: %y\n", v, form(l));
    }
}

destructor_rows();
held_rows();
