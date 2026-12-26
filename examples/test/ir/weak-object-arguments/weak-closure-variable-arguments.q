#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a value is given through a weakly assigned local that a closure uses as well: the read of such a local always takes a
# reference to the value, which the parameter takes over, so that the caller holds nothing during the call;
# WeakObjectArguments-6.qtest runs it in every execution mode, where its output must be that of the AST interpreter;
# the arguments are the number of rounds and optionally the name of the only row to run

%modern
%allow-weak-references
%disable-all-warnings

class Item {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        printf("destroyed %d\n", n);
    }
}

#! the only strong holder of the object while a row runs
our *Item held;

sub drop() {
    remove held;
    print("dropped\n");
}

#! the only strong holder of the hash or list, and so of the object in it, while a row runs
our auto box;

sub drop_box() {
    remove box;
    print("dropped\n");
}

#! the change of the parameter is seen through a weak reference to it, and not in the variable of the caller
auto sub change_hash(auto p, auto ignored) {
    auto q;
    q := p;
    p.b = 2;
    return q.b;
}

#! the parameter is a copy, as a weak reference designates the argument; once the last other holder of the original
#! is gone, only the copy holds the object, so that the write of the parameter releases it
sub write_container(auto p) {
    drop_box();
    p = 7;
    printf("written %d\n", p);
}

#! the last other holder goes away, and the write of the parameter releases the object
auto sub write_object(auto p) {
    drop();
    int n = p.n;
    p = 7;
    printf("written %d\n", p);
    return n;
}

#! as write_object(), and raises an exception
auto sub write_object_raise(auto p) {
    drop();
    int n = p.n;
    p = 7;
    printf("written %d\n", p);
    throw "ROW", sprintf("raised %d", n);
}

#! the caller keeps the object: the parameter's reference is not the last one
auto sub write_held_object(auto p) {
    int n = p.n;
    p = 7;
    printf("written %d\n", p);
    return n;
}

sub row_hash_item(int id) {
    box = {"item": new Item(id)};
    auto w;
    w := box;
    code seen = bool sub () { return exists w; };
    write_container(w);
    printf("hash_item %s\n", box ? "held" : "not held");
}

sub row_list_item(int id) {
    box = (new Item(id), id);
    auto w;
    w := box;
    code seen = bool sub () { return exists w; };
    write_container(w);
    printf("list_item %s\n", box ? "held" : "not held");
}

#! w still designates the hash, so the parameter takes a copy of it
sub row_hash_held(int id) {
    auto h = {"a": id, "b": 1};
    auto w;
    w := h;
    code seen = auto sub () { return w.b; };
    printf("hash_held %y %y %y\n", change_hash(w, id), h.b, seen());
}

sub row_object(int id) {
    held = new Item(id);
    Item w := held;
    code seen = bool sub () { return exists w; };
    auto rv = write_object(w);
    printf("object %y %s\n", rv, held ? "held" : "not held");
}

sub row_object_auto(int id) {
    held = new Item(id);
    auto w;
    w := held;
    code seen = bool sub () { return exists w; };
    auto rv = write_object(w);
    printf("object_auto %y %s\n", rv, held ? "held" : "not held");
}

sub row_object_raise(int id) {
    held = new Item(id);
    Item w := held;
    code seen = bool sub () { return exists w; };
    try {
        write_object_raise(w);
    } catch (hash<ExceptionInfo> ex) {
        printf("object_raise %s: %s\n", ex.err, ex.desc);
    }
}

sub row_object_held(int id) {
    held = new Item(id);
    Item w := held;
    code seen = int sub () { return w.n; };
    auto rv = write_held_object(w);
    printf("object_held %y %d\n", rv, seen());
    drop();
}

int rounds = ARGV[0].toInt();
*string only = ARGV[1];

#! returns True if the row runs
bool sub runs(string row) {
    return !only || only == row;
}

for (int i = 1; i <= rounds; ++i) {
    if (runs("hash_item")) {
        row_hash_item(i);
    }
    if (runs("list_item")) {
        row_list_item(i);
    }
    if (runs("hash_held")) {
        row_hash_held(i);
    }
    if (runs("object")) {
        row_object(i);
    }
    if (runs("object_auto")) {
        row_object_auto(i);
    }
    if (runs("object_raise")) {
        row_object_raise(i);
    }
    if (runs("object_held")) {
        row_object_held(i);
    }
}
