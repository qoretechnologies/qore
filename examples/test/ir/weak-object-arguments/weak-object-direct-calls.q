#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# an object is given through a weakly assigned local of a declared type, so that native code calls the function directly
# instead of having its arguments bound when the call runs; the only other holder of the object is a global variable;
# WeakObjectArguments-5.qtest runs it in every execution mode, where its output must be that of the AST interpreter, and
# checks in the code that qcc makes that the calls are direct, except that of row_bound_read(); the argument is the
# number of rounds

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

#! a constant has a value of the parameter's type, which a list with evaluated elements does not prove
/** A call is direct only if the value of each argument for a parameter with a declared type is known to have the type; a
    parameter without one takes any value.  The functions of the taken_* rows so have a parameter without a type for the
    temporary list, and get this one for the parameter that they write.
*/
const list<auto> KL = (1, "x");

#! the only strong holder of the object while a row runs
our *Item held;

sub drop() {
    remove held;
    print("dropped\n");
}

#! the object is only read, and both lists are taken over from the caller
int sub taken_read(any o, any a, list<auto> l) {
    int n = o.n;
    l = ();
    return a.size() + l.size() == 2 ? n : 0;
}

#! the last holder of the object goes away, then the object is read
int sub taken_read_drop(any o, any a, list<auto> l) {
    drop();
    int n = o.n;
    l = ();
    return a.size() + l.size() == 2 ? n : 0;
}

#! the list is given to the parameter with a declared type
int sub bound_read(any o, list<auto> l) {
    int n = o.n;
    l = ();
    return n + l.size();
}

final class Calls {
    static int taken_static(any o, any a, list<auto> l) {
        drop();
        int n = o.n;
        l = ();
        return a.size() + l.size() == 2 ? n : 0;
    }

    #! in the class: a call of a static method from outside the class is made by the runtime library when it runs
    static row_taken_static(int id) {
        held = new Item(id);
        Item w := held;
        int n = Calls::taken_static(w, (id, new Item(100)), KL);
        finish("taken_static", n);
    }

    int taken_method(any o, any a, list<auto> l) {
        drop();
        int n = o.n;
        l = ();
        return a.size() + l.size() == 2 ? n : 0;
    }
}

#! the parameter is borrowed from the caller in an executable made by qcc
int sub borrowed_read(auto o) {
    int n = o.n;
    return n;
}

int sub borrowed_read_drop(auto o) {
    drop();
    int n = o.n;
    return n;
}

auto sub borrowed_give_back(auto o) {
    drop();
    return o;
}

int sub borrowed_raise(auto o) {
    drop();
    if (o.n > 0) {
        throw "ROW", sprintf("raised %d", o.n);
    }
    return 0;
}

int sub borrowed_beside(auto o, string s) {
    drop();
    return o.n + s.size();
}

#! the end of a row: the object must live as long as the global variable holds it, and no longer
sub finish(string row, int n) {
    printf("%s %d %s\n", row, n, held ? "held" : "not held");
    remove held;
    print("released\n");
}

# the call hands the lists over to the function, but never what the read of the weakly assigned local gives
sub row_taken_read(int id) {
    held = new Item(id);
    Item w := held;
    int n = taken_read(w, (id, new Item(100)), KL);
    finish("taken_read", n);
}

sub row_taken_read_drop(int id) {
    held = new Item(id);
    Item w := held;
    int n = taken_read_drop(w, (id, new Item(100)), KL);
    finish("taken_read_drop", n);
}

sub row_taken_object(int id) {
    held = new Item(id);
    object w := held;
    int n = taken_read_drop(w, (id, new Item(100)), KL);
    finish("taken_object", n);
}

sub row_taken_method(int id) {
    Calls c();
    held = new Item(id);
    Item w := held;
    int n = c.taken_method(w, (id, new Item(100)), KL);
    finish("taken_method", n);
}

# the arguments of this call are bound, as the type of the list is not proven; the output is that of a direct call
sub row_bound_read(int id) {
    held = new Item(id);
    Item w := held;
    int n = bound_read(w, (id, new Item(100)));
    finish("bound_read", n);
}

sub row_borrowed_read(int id) {
    held = new Item(id);
    Item w := held;
    int n = borrowed_read(w);
    finish("borrowed_read", n);
}

sub row_borrowed_read_drop(int id) {
    held = new Item(id);
    Item w := held;
    int n = borrowed_read_drop(w);
    finish("borrowed_read_drop", n);
}

sub row_borrowed_give_back(int id) {
    held = new Item(id);
    Item w := held;
    auto rv = borrowed_give_back(w);
    finish("borrowed_give_back", rv.n);
}

sub row_borrowed_raise(int id) {
    held = new Item(id);
    Item w := held;
    int n = 0;
    try {
        n = borrowed_raise(w);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    finish("borrowed_raise", n);
}

sub row_borrowed_beside(int id) {
    string s = "abc";
    held = new Item(id);
    Item w := held;
    int n = borrowed_beside(w, s);
    finish("borrowed_beside", n);
}

int rounds = ARGV[0].toInt();
for (int i = 1; i <= rounds; ++i) {
    row_taken_read(i);
    row_taken_read_drop(i);
    row_taken_object(i);
    Calls::row_taken_static(i);
    row_taken_method(i);
    row_bound_read(i);
    row_borrowed_read(i);
    row_borrowed_read_drop(i);
    row_borrowed_give_back(i);
    row_borrowed_raise(i);
    row_borrowed_beside(i);
}
