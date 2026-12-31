#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a local that the function also assigns weakly holds a list, a hash or a string itself when it is read, and a later
# operand of the same expression assigns the local; weak-local-direct-values.qtest runs it in every execution mode,
# where its output must be that of the AST interpreter; the argument is the number of rounds

%modern
%allow-weak-references
%allow-opaque-references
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

#! an object whose destructor raises an exception
class Raiser {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        printf("raising %d\n", n);
        throw "DESTROYED", sprintf("raised by the destructor of %d", n);
    }
}

our list<auto> other_list = (1, 2);
our hash<auto> other_hash = {"a": 1};

auto sub make_list(int n) {
    return (n, new Item(n), "element " + n);
}

auto sub make_hash(int n) {
    return {"n": n, "o": new Item(n), "s": "value " + n};
}

auto sub make_raiser_list(int n) {
    return (n, new Raiser(n));
}

auto sub make_raiser_hash(int n) {
    return {"n": n, "o": new Raiser(n)};
}

auto sub make_string(int n) {
    return strmul("text " + n, 20);
}

string sub show(auto v) {
    switch (v.typeCode()) {
        case NT_LIST: return "list " + (map show($1), v).join(",");
        case NT_HASH: return "hash " + (map $1.key + "=" + show($1.value), v.pairIterator()).join(",");
        case NT_OBJECT: return "object " + v.n;
    }
    return sprintf("%y", v);
}

int sub two(auto a, auto b) {
    printf("two %s | %s\n", show(a), show(b));
    return 1;
}

int sub read_first(auto a, *string s) {
    printf("first %s\n", show(a));
    return 1;
}

int sub write_first(auto a, *string s) {
    a += a;
    printf("written %s\n", show(a));
    return 1;
}

auto sub set(reference<auto> r) {
    r = 0;
    return "s";
}

sub raise_after(auto a) {
    throw "ROW", "raised";
}

sub row_list_plain(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_plain %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_plain %s: %s\n", ex.err, ex.desc);
    }
    printf("list_plain left %s\n", show(w));
}

sub row_list_plain_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_plain_opaque %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_plain_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_plain_opaque left %s\n", show(w));
}

sub row_list_written(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_written %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_written %s: %s\n", ex.err, ex.desc);
    }
    printf("list_written left %s\n", show(w));
}

sub row_list_written_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_written_opaque %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_written_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_written_opaque left %s\n", show(w));
}

sub row_list_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument left %s\n", show(w));
}

sub row_list_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument_opaque %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_opaque left %s\n", show(w));
}

sub row_list_receiver_same(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver_same %y\n", w.contains(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_same %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_same left %s\n", show(w));
}

sub row_list_receiver_same_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver_same_opaque %y\n", w.contains(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_same_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_same_opaque left %s\n", show(w));
}

sub row_list_argument_remove(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument_remove %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_remove %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_remove left %s\n", show(w));
}

sub row_list_argument_remove_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument_remove_opaque %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_remove_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_remove_opaque left %s\n", show(w));
}

sub row_list_argument_reference(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument_reference %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_reference %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_reference left %s\n", show(w));
}

sub row_list_argument_reference_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_argument_reference_opaque %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_reference_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_reference_opaque left %s\n", show(w));
}

sub row_list_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_literal %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("list_literal left %s\n", show(w));
}

sub row_list_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_literal_opaque %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_literal_opaque left %s\n", show(w));
}

sub row_list_hash_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_hash_literal %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_hash_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("list_hash_literal left %s\n", show(w));
}

sub row_list_hash_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_hash_literal_opaque %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_hash_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_hash_literal_opaque left %s\n", show(w));
}

sub row_list_receiver(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver left %s\n", show(w));
}

sub row_list_receiver_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver_opaque %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_opaque left %s\n", show(w));
}

sub row_list_receiver_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver_argument %y\n", w.contains((w = 0) ? 1 : n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_argument left %s\n", show(w));
}

sub row_list_receiver_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_receiver_argument_opaque %y\n", w.contains((w = 0) ? 1 : n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_argument_opaque left %s\n", show(w));
}

sub row_list_equal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_equal %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal %s: %s\n", ex.err, ex.desc);
    }
    printf("list_equal left %s\n", show(w));
}

sub row_list_equal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_equal_opaque %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_equal_opaque left %s\n", show(w));
}

sub row_list_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_raise %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_raise left %s\n", show(w));
}

sub row_list_raise_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_raise_opaque %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_raise_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_raise_opaque left %s\n", show(w));
}

sub row_list_plus(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_plus %y\n", show(w + (w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_plus %s: %s\n", ex.err, ex.desc);
    }
    printf("list_plus left %s\n", show(w));
}

sub row_list_plus_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_plus_opaque %y\n", show(w + (w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_plus_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_plus_opaque left %s\n", show(w));
}

sub row_hash_plain(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_plain %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_plain %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_plain left %s\n", show(w));
}

sub row_hash_plain_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_plain_opaque %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_plain_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_plain_opaque left %s\n", show(w));
}

sub row_hash_written(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_written %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_written %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_written left %s\n", show(w));
}

sub row_hash_written_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_written_opaque %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_written_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_written_opaque left %s\n", show(w));
}

sub row_hash_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument left %s\n", show(w));
}

sub row_hash_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument_opaque %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_opaque left %s\n", show(w));
}

sub row_hash_receiver_same(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver_same %y\n", w.hasKey(show(w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_same %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_same left %s\n", show(w));
}

sub row_hash_receiver_same_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver_same_opaque %y\n", w.hasKey(show(w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_same_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_same_opaque left %s\n", show(w));
}

sub row_hash_argument_remove(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument_remove %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_remove %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_remove left %s\n", show(w));
}

sub row_hash_argument_remove_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument_remove_opaque %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_remove_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_remove_opaque left %s\n", show(w));
}

sub row_hash_argument_reference(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument_reference %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_reference %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_reference left %s\n", show(w));
}

sub row_hash_argument_reference_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_argument_reference_opaque %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_reference_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_reference_opaque left %s\n", show(w));
}

sub row_hash_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_literal %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_literal left %s\n", show(w));
}

sub row_hash_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_literal_opaque %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_literal_opaque left %s\n", show(w));
}

sub row_hash_hash_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_hash_literal %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_hash_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_hash_literal left %s\n", show(w));
}

sub row_hash_hash_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_hash_literal_opaque %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_hash_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_hash_literal_opaque left %s\n", show(w));
}

sub row_hash_receiver(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver left %s\n", show(w));
}

sub row_hash_receiver_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver_opaque %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_opaque left %s\n", show(w));
}

sub row_hash_receiver_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver_argument %y\n", w.hasKey((w = 0) ? "x" : "n"));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_argument left %s\n", show(w));
}

sub row_hash_receiver_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_receiver_argument_opaque %y\n", w.hasKey((w = 0) ? "x" : "n"));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_argument_opaque left %s\n", show(w));
}

sub row_hash_equal(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_equal %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_equal %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_equal left %s\n", show(w));
}

sub row_hash_equal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_equal_opaque %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_equal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_equal_opaque left %s\n", show(w));
}

sub row_hash_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_raise %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_raise left %s\n", show(w));
}

sub row_hash_raise_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_hash;
    }
    w = make_hash(n);
    try {
        printf("hash_raise_opaque %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_raise_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_raise_opaque left %s\n", show(w));
}

sub row_string_plain(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_plain %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_plain %s: %s\n", ex.err, ex.desc);
    }
    printf("string_plain left %s\n", show(w));
}

sub row_string_plain_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_plain_opaque %y\n", read_first(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_plain_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_plain_opaque left %s\n", show(w));
}

sub row_string_written(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_written %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_written %s: %s\n", ex.err, ex.desc);
    }
    printf("string_written left %s\n", show(w));
}

sub row_string_written_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_written_opaque %y\n", write_first(w, "s"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_written_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_written_opaque left %s\n", show(w));
}

sub row_string_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument left %s\n", show(w));
}

sub row_string_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument_opaque %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument_opaque left %s\n", show(w));
}

sub row_string_receiver_same(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver_same %y\n", w.find(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver_same %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver_same left %s\n", show(w));
}

sub row_string_receiver_same_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver_same_opaque %y\n", w.find(w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver_same_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver_same_opaque left %s\n", show(w));
}

sub row_string_argument_remove(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument_remove %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument_remove %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument_remove left %s\n", show(w));
}

sub row_string_argument_remove_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument_remove_opaque %y\n", two(w, remove w));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument_remove_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument_remove_opaque left %s\n", show(w));
}

sub row_string_argument_reference(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument_reference %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument_reference %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument_reference left %s\n", show(w));
}

sub row_string_argument_reference_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_argument_reference_opaque %y\n", read_first(w, set(\w)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_argument_reference_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_argument_reference_opaque left %s\n", show(w));
}

sub row_string_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_literal %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("string_literal left %s\n", show(w));
}

sub row_string_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_literal_opaque %y\n", show((w, w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_literal_opaque left %s\n", show(w));
}

sub row_string_hash_literal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_hash_literal %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_hash_literal %s: %s\n", ex.err, ex.desc);
    }
    printf("string_hash_literal left %s\n", show(w));
}

sub row_string_hash_literal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_hash_literal_opaque %y\n", show({"a": w, "b": (w = 0)}));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_hash_literal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_hash_literal_opaque left %s\n", show(w));
}

sub row_string_receiver(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver %y\n", w.length() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver left %s\n", show(w));
}

sub row_string_receiver_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver_opaque %y\n", w.length() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver_opaque left %s\n", show(w));
}

sub row_string_receiver_argument(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver_argument %y\n", w.find((w = 0) ? "x" : "ext"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver_argument %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver_argument left %s\n", show(w));
}

sub row_string_receiver_argument_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_receiver_argument_opaque %y\n", w.find((w = 0) ? "x" : "ext"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_receiver_argument_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_receiver_argument_opaque left %s\n", show(w));
}

sub row_string_equal(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_equal %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_equal %s: %s\n", ex.err, ex.desc);
    }
    printf("string_equal left %s\n", show(w));
}

sub row_string_equal_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_equal_opaque %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_equal_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_equal_opaque left %s\n", show(w));
}

sub row_string_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_raise %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("string_raise left %s\n", show(w));
}

sub row_string_raise_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_raise_opaque %y\n", two(w, raise_after(w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_raise_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_raise_opaque left %s\n", show(w));
}

sub row_string_concat(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_concat %y\n", w + (w = "z"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_concat %s: %s\n", ex.err, ex.desc);
    }
    printf("string_concat left %s\n", show(w));
}

sub row_string_concat_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_concat_opaque %y\n", w + (w = "z"));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_concat_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_concat_opaque left %s\n", show(w));
}

sub row_list_nothing_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_nothing_merge %y\n", two(w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_nothing_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("list_nothing_merge left %s\n", show(w));
}

sub row_list_nothing_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    printf("list_nothing_merge_no_try %y\n", two(w ?? other_list, w = 0));
    printf("list_nothing_merge_no_try left %s\n", show(w));
}

sub row_list_nothing_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_nothing_merge_opaque %y\n", two(w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_nothing_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_nothing_merge_opaque left %s\n", show(w));
}

sub row_list_nothing_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    printf("list_nothing_merge_opaque_no_try %y\n", two(w ?? other_list, w = 0));
    printf("list_nothing_merge_opaque_no_try left %s\n", show(w));
}

sub row_list_condition_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_condition_merge %y\n", two(n > 0 ? w : other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_condition_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("list_condition_merge left %s\n", show(w));
}

sub row_list_condition_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    printf("list_condition_merge_no_try %y\n", two(n > 0 ? w : other_list, w = 0));
    printf("list_condition_merge_no_try left %s\n", show(w));
}

sub row_list_condition_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_condition_merge_opaque %y\n", two(n > 0 ? w : other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_condition_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_condition_merge_opaque left %s\n", show(w));
}

sub row_list_condition_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    printf("list_condition_merge_opaque_no_try %y\n", two(n > 0 ? w : other_list, w = 0));
    printf("list_condition_merge_opaque_no_try left %s\n", show(w));
}

sub row_list_value_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_value_merge %y\n", two(w ?* other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_value_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("list_value_merge left %s\n", show(w));
}

sub row_list_value_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    printf("list_value_merge_no_try %y\n", two(w ?* other_list, w = 0));
    printf("list_value_merge_no_try left %s\n", show(w));
}

sub row_list_value_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    try {
        printf("list_value_merge_opaque %y\n", two(w ?* other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_value_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("list_value_merge_opaque left %s\n", show(w));
}

sub row_list_value_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_list(n);
    printf("list_value_merge_opaque_no_try %y\n", two(w ?* other_list, w = 0));
    printf("list_value_merge_opaque_no_try left %s\n", show(w));
}

sub row_hash_nothing_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_nothing_merge %y\n", two(w ?? other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_nothing_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_nothing_merge left %s\n", show(w));
}

sub row_hash_nothing_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    printf("hash_nothing_merge_no_try %y\n", two(w ?? other_hash, w = 0));
    printf("hash_nothing_merge_no_try left %s\n", show(w));
}

sub row_hash_nothing_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_nothing_merge_opaque %y\n", two(w ?? other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_nothing_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_nothing_merge_opaque left %s\n", show(w));
}

sub row_hash_nothing_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    printf("hash_nothing_merge_opaque_no_try %y\n", two(w ?? other_hash, w = 0));
    printf("hash_nothing_merge_opaque_no_try left %s\n", show(w));
}

sub row_hash_condition_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_condition_merge %y\n", two(n > 0 ? w : other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_condition_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_condition_merge left %s\n", show(w));
}

sub row_hash_condition_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    printf("hash_condition_merge_no_try %y\n", two(n > 0 ? w : other_hash, w = 0));
    printf("hash_condition_merge_no_try left %s\n", show(w));
}

sub row_hash_condition_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_condition_merge_opaque %y\n", two(n > 0 ? w : other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_condition_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_condition_merge_opaque left %s\n", show(w));
}

sub row_hash_condition_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    printf("hash_condition_merge_opaque_no_try %y\n", two(n > 0 ? w : other_hash, w = 0));
    printf("hash_condition_merge_opaque_no_try left %s\n", show(w));
}

sub row_hash_value_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_value_merge %y\n", two(w ?* other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_value_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_value_merge left %s\n", show(w));
}

sub row_hash_value_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_hash(n);
    printf("hash_value_merge_no_try %y\n", two(w ?* other_hash, w = 0));
    printf("hash_value_merge_no_try left %s\n", show(w));
}

sub row_hash_value_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    try {
        printf("hash_value_merge_opaque %y\n", two(w ?* other_hash, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_value_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_value_merge_opaque left %s\n", show(w));
}

sub row_hash_value_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_hash(n);
    printf("hash_value_merge_opaque_no_try %y\n", two(w ?* other_hash, w = 0));
    printf("hash_value_merge_opaque_no_try left %s\n", show(w));
}

sub row_string_nothing_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_nothing_merge %y\n", two(w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_nothing_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("string_nothing_merge left %s\n", show(w));
}

sub row_string_nothing_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    printf("string_nothing_merge_no_try %y\n", two(w ?? other_list, w = 0));
    printf("string_nothing_merge_no_try left %s\n", show(w));
}

sub row_string_nothing_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_nothing_merge_opaque %y\n", two(w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_nothing_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_nothing_merge_opaque left %s\n", show(w));
}

sub row_string_nothing_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    printf("string_nothing_merge_opaque_no_try %y\n", two(w ?? other_list, w = 0));
    printf("string_nothing_merge_opaque_no_try left %s\n", show(w));
}

sub row_string_condition_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_condition_merge %y\n", two(n > 0 ? w : other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_condition_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("string_condition_merge left %s\n", show(w));
}

sub row_string_condition_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    printf("string_condition_merge_no_try %y\n", two(n > 0 ? w : other_list, w = 0));
    printf("string_condition_merge_no_try left %s\n", show(w));
}

sub row_string_condition_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_condition_merge_opaque %y\n", two(n > 0 ? w : other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_condition_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_condition_merge_opaque left %s\n", show(w));
}

sub row_string_condition_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    printf("string_condition_merge_opaque_no_try %y\n", two(n > 0 ? w : other_list, w = 0));
    printf("string_condition_merge_opaque_no_try left %s\n", show(w));
}

sub row_string_value_merge(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    try {
        printf("string_value_merge %y\n", two(w ?* other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_value_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("string_value_merge left %s\n", show(w));
}

sub row_string_value_merge_no_try(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_string(n);
    printf("string_value_merge_no_try %y\n", two(w ?* other_list, w = 0));
    printf("string_value_merge_no_try left %s\n", show(w));
}

sub row_string_value_merge_opaque(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    try {
        printf("string_value_merge_opaque %y\n", two(w ?* other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("string_value_merge_opaque %s: %s\n", ex.err, ex.desc);
    }
    printf("string_value_merge_opaque left %s\n", show(w));
}

sub row_string_value_merge_opaque_no_try(int n) {
    auto w;
    if (n < 0) {
        w @= other_list;
    }
    w = make_string(n);
    printf("string_value_merge_opaque_no_try %y\n", two(w ?* other_list, w = 0));
    printf("string_value_merge_opaque_no_try left %s\n", show(w));
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_list_equal_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_equal_destructor_raise %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_equal_destructor_raise left %y\n", w);
}

auto sub call_list_equal_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = w == (w = 0);
    printf("list_equal_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_equal_destructor_raise_no_try(int n) {
    try {
        printf("list_equal_destructor_raise_no_try %y\n", call_list_equal_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_list_equal_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_list(n * 10 + i);
        printf("list_equal_loop %y\n", w == (w = 0));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_list_argument_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_argument_destructor_raise %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_argument_destructor_raise left %y\n", w);
}

auto sub call_list_argument_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = two(w, w = 0);
    printf("list_argument_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_argument_destructor_raise_no_try(int n) {
    try {
        printf("list_argument_destructor_raise_no_try %y\n", call_list_argument_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_argument_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_list_argument_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_list(n * 10 + i);
        printf("list_argument_loop %y\n", two(w, w = 0));
    }
}

#! a call that must not run after the release of a value raised an exception in its argument
int sub report(auto a) {
    printf("called with %y\n", a);
    return 1;
}

sub row_list_equal_argument_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_equal_argument_raise %y\n", report(w == (w = 0)));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal_argument_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_equal_argument_raise left %y\n", w);
}

#! as above, with no try block in the function that has the expression
auto sub call_list_equal_argument_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = report(w == (w = 0));
    printf("list_equal_argument_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_equal_argument_raise_no_try(int n) {
    try {
        printf("list_equal_argument_raise_no_try %y\n", call_list_equal_argument_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_equal_argument_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the value of an operator that can give one of two values is released when the call returns
sub row_list_nothing_merge_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_nothing_merge_destructor_raise %y\n", two(w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_nothing_merge_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_nothing_merge_destructor_raise left %y\n", w);
}

#! as above, with no try block in the function that has the expression
auto sub call_list_nothing_merge_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = two(w ?? other_list, w = 0);
    printf("list_nothing_merge_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_nothing_merge_destructor_raise_no_try(int n) {
    try {
        printf("list_nothing_merge_destructor_raise_no_try %y\n", call_list_nothing_merge_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_nothing_merge_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

sub row_list_value_merge_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_value_merge_destructor_raise %y\n", two(w ?* other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_value_merge_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_value_merge_destructor_raise left %y\n", w);
}

#! as above, with no try block in the function that has the expression
auto sub call_list_value_merge_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = two(w ?* other_list, w = 0);
    printf("list_value_merge_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_value_merge_destructor_raise_no_try(int n) {
    try {
        printf("list_value_merge_destructor_raise_no_try %y\n", call_list_value_merge_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_value_merge_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

sub row_list_chain_merge(int n) {
    auto w;
    *list<auto> none = n < 0 ? other_list : NOTHING;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        printf("list_chain_merge %y\n", two(none ?? w ?? other_list, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_chain_merge %s: %s\n", ex.err, ex.desc);
    }
    printf("list_chain_merge left %y\n", w);
}

#! as above, with no try block in the function that has the expression
auto sub call_list_chain_merge(int n) {
    auto w;
    *list<auto> none = n < 0 ? other_list : NOTHING;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    auto rv = two(none ?? w ?? other_list, w = 0);
    printf("list_chain_merge_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_chain_merge_no_try(int n) {
    try {
        printf("list_chain_merge_no_try %y\n", call_list_chain_merge(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_chain_merge_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! an exception raised in a loop over the value is caught by the function, whose cleanup releases the value first
sub row_list_foreach_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        try {
            foreach auto x in (w) {
                if ($# == 1) {
                    throw "LOOP";
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("list_foreach_raise %s\n", ex.err);
            w = 0;
            printf("list_foreach_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_foreach_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_foreach_raise left %y\n", w);
}

sub row_list_foreach_raise_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        try {
            foreach auto x in (w) {
                if ($# == 1) {
                    throw "LOOP";
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("list_foreach_raise_destructor_raise %s\n", ex.err);
            w = 0;
            printf("list_foreach_raise_destructor_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_foreach_raise_destructor_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_foreach_raise_destructor_raise left %y\n", w);
}

sub row_list_foreach_assign_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        try {
            foreach auto x in (w) {
                w = 0;
                throw "LOOP";
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("list_foreach_assign_raise %s\n", ex.err);
            w = 0;
            printf("list_foreach_assign_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_foreach_assign_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_foreach_assign_raise left %y\n", w);
}

sub row_list_foreach_assign_raise_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        try {
            foreach auto x in (w) {
                w = 0;
                throw "LOOP";
            }
        } catch (hash<ExceptionInfo> ex) {
            printf("list_foreach_assign_raise_destructor_raise %s\n", ex.err);
            w = 0;
            printf("list_foreach_assign_raise_destructor_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_foreach_assign_raise_destructor_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_foreach_assign_raise_destructor_raise left %y\n", w);
}

sub row_list_map_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    try {
        try {
            auto x = map raise_after($1), w;
            printf("%y\n", x);
        } catch (hash<ExceptionInfo> ex) {
            printf("list_map_raise %s\n", ex.err);
            w = 0;
            printf("list_map_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_map_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_map_raise left %y\n", w);
}

sub row_list_map_raise_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        try {
            auto x = map raise_after($1), w;
            printf("%y\n", x);
        } catch (hash<ExceptionInfo> ex) {
            printf("list_map_raise_destructor_raise %s\n", ex.err);
            w = 0;
            printf("list_map_raise_destructor_raise caught\n");
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("list_map_raise_destructor_raise outer %s: %s\n", ex.err, ex.desc);
    }
    printf("list_map_raise_destructor_raise left %y\n", w);
}

#! operators that cannot raise an exception themselves
sub row_list_identical_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_identical_destructor_raise %y\n", w === (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_identical_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_identical_destructor_raise left %y\n", w);
}

sub row_list_not_identical_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_not_identical_destructor_raise %y\n", w !== (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_not_identical_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_not_identical_destructor_raise left %y\n", w);
}

#! the call runs again in a loop, each time with a new value
sub row_list_nothing_merge_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_list(n * 10 + i);
        printf("list_nothing_merge_loop %y\n", two(w ?? other_list, w = 0));
    }
}

#! the value is read once before the loop that uses it
sub row_list_nothing_merge_before_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_list(n);
    auto v = w ?? other_list;
    for (int i = 0; i < 3; ++i) {
        printf("list_nothing_merge_before_loop %y\n", two(v, w = i));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_list_receiver_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_receiver_destructor_raise %y\n", w.contains((w = 0) ? 1 : n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_receiver_destructor_raise left %y\n", w);
}

auto sub call_list_receiver_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = w.contains((w = 0) ? 1 : n);
    printf("list_receiver_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_receiver_destructor_raise_no_try(int n) {
    try {
        printf("list_receiver_destructor_raise_no_try %y\n", call_list_receiver_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_receiver_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_list_receiver_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_list(n * 10 + i);
        printf("list_receiver_loop %y\n", w.contains((w = 0) ? 1 : n));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_list_size_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    try {
        printf("list_size_destructor_raise %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_size_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("list_size_destructor_raise left %y\n", w);
}

auto sub call_list_size_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    w = make_raiser_list(n);
    auto rv = w.size() + (w = 0);
    printf("list_size_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_list_size_destructor_raise_no_try(int n) {
    try {
        printf("list_size_destructor_raise_no_try %y\n", call_list_size_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("list_size_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_list_size_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_list;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_list(n * 10 + i);
        printf("list_size_loop %y\n", w.size() + (w = 0));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_hash_equal_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    try {
        printf("hash_equal_destructor_raise %y\n", w == (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_equal_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_equal_destructor_raise left %y\n", w);
}

auto sub call_hash_equal_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    auto rv = w == (w = 0);
    printf("hash_equal_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_hash_equal_destructor_raise_no_try(int n) {
    try {
        printf("hash_equal_destructor_raise_no_try %y\n", call_hash_equal_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_equal_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_hash_equal_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_hash(n * 10 + i);
        printf("hash_equal_loop %y\n", w == (w = 0));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_hash_argument_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    try {
        printf("hash_argument_destructor_raise %y\n", two(w, w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_argument_destructor_raise left %y\n", w);
}

auto sub call_hash_argument_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    auto rv = two(w, w = 0);
    printf("hash_argument_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_hash_argument_destructor_raise_no_try(int n) {
    try {
        printf("hash_argument_destructor_raise_no_try %y\n", call_hash_argument_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_argument_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_hash_argument_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_hash(n * 10 + i);
        printf("hash_argument_loop %y\n", two(w, w = 0));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_hash_receiver_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    try {
        printf("hash_receiver_destructor_raise %y\n", w.hasKey((w = 0) ? "a" : "n"));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_receiver_destructor_raise left %y\n", w);
}

auto sub call_hash_receiver_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    auto rv = w.hasKey((w = 0) ? "a" : "n");
    printf("hash_receiver_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_hash_receiver_destructor_raise_no_try(int n) {
    try {
        printf("hash_receiver_destructor_raise_no_try %y\n", call_hash_receiver_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_receiver_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_hash_receiver_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_hash(n * 10 + i);
        printf("hash_receiver_loop %y\n", w.hasKey((w = 0) ? "a" : "n"));
    }
}

#! the release of the value read, which the later operand left with its last reference, raises an exception
sub row_hash_size_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    try {
        printf("hash_size_destructor_raise %y\n", w.size() + (w = 0));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_size_destructor_raise %s: %s\n", ex.err, ex.desc);
    }
    printf("hash_size_destructor_raise left %y\n", w);
}

auto sub call_hash_size_destructor_raise(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = make_raiser_hash(n);
    auto rv = w.size() + (w = 0);
    printf("hash_size_destructor_raise_no_try after the expression: %y\n", rv);
    return rv;
}

sub row_hash_size_destructor_raise_no_try(int n) {
    try {
        printf("hash_size_destructor_raise_no_try %y\n", call_hash_size_destructor_raise(n));
    } catch (hash<ExceptionInfo> ex) {
        printf("hash_size_destructor_raise_no_try %s: %s\n", ex.err, ex.desc);
    }
}

#! the expression runs again in a loop, each time with a new value
sub row_hash_size_loop(int n) {
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    for (int i = 0; i < 3; ++i) {
        w = make_hash(n * 10 + i);
        printf("hash_size_loop %y\n", w.size() + (w = 0));
    }
}

#! passes a value that a weakly assigned local holds itself to a method, and a later argument assigns the local
class Caller {
    int two(auto a, auto b) {
        printf("method %s | %s\n", a.typeCode() == NT_LIST ? "list" : "hash", show(b));
        return 1;
    }

    auto self_call(int n, bool raiser) {
        auto w;
        if (n < 0) {
            w := other_list;
        }
        w = raiser ? make_raiser_list(n) : make_list(n);
        try {
            auto rv = two(w, w = 0);
            printf("self call after the expression: %y\n", rv);
        } catch (hash<ExceptionInfo> ex) {
            printf("self call %s: %s\n", ex.err, ex.desc);
        }
        return w;
    }

    auto self_call_no_try(int n, bool raiser) {
        auto w;
        if (n < 0) {
            w := other_hash;
        }
        w = raiser ? make_raiser_hash(n) : make_hash(n);
        auto rv = two(w, w = 0);
        printf("self call without try after the expression: %y\n", rv);
        return rv;
    }
}

sub row_method(int n, bool raiser) {
    Caller c();
    auto w;
    if (n < 0) {
        w := other_hash;
    }
    w = raiser ? make_raiser_hash(n) : make_hash(n);
    try {
        auto rv = c.two(w, w = 0);
        printf("method after the expression: %y\n", rv);
    } catch (hash<ExceptionInfo> ex) {
        printf("method %s: %s\n", ex.err, ex.desc);
    }
    printf("method left %y\n", w);
}

sub row_self_call(int n, bool raiser) {
    Caller c();
    printf("self call left %y\n", c.self_call(n, raiser));
    try {
        printf("self call without try %y\n", c.self_call_no_try(n, raiser));
    } catch (hash<ExceptionInfo> ex) {
        printf("self call without try %s: %s\n", ex.err, ex.desc);
    }
}

int rounds = ARGV[0].toInt();
for (int i = 1; i <= rounds; ++i) {
    print("row list_plain\n");
    row_list_plain(i);
    print("row list_plain_opaque\n");
    row_list_plain_opaque(i);
    print("row list_written\n");
    row_list_written(i);
    print("row list_written_opaque\n");
    row_list_written_opaque(i);
    print("row list_argument\n");
    row_list_argument(i);
    print("row list_argument_opaque\n");
    row_list_argument_opaque(i);
    print("row list_receiver_same\n");
    row_list_receiver_same(i);
    print("row list_receiver_same_opaque\n");
    row_list_receiver_same_opaque(i);
    print("row list_argument_remove\n");
    row_list_argument_remove(i);
    print("row list_argument_remove_opaque\n");
    row_list_argument_remove_opaque(i);
    print("row list_argument_reference\n");
    row_list_argument_reference(i);
    print("row list_argument_reference_opaque\n");
    row_list_argument_reference_opaque(i);
    print("row list_literal\n");
    row_list_literal(i);
    print("row list_literal_opaque\n");
    row_list_literal_opaque(i);
    print("row list_hash_literal\n");
    row_list_hash_literal(i);
    print("row list_hash_literal_opaque\n");
    row_list_hash_literal_opaque(i);
    print("row list_receiver\n");
    row_list_receiver(i);
    print("row list_receiver_opaque\n");
    row_list_receiver_opaque(i);
    print("row list_receiver_argument\n");
    row_list_receiver_argument(i);
    print("row list_receiver_argument_opaque\n");
    row_list_receiver_argument_opaque(i);
    print("row list_equal\n");
    row_list_equal(i);
    print("row list_equal_opaque\n");
    row_list_equal_opaque(i);
    print("row list_raise\n");
    row_list_raise(i);
    print("row list_raise_opaque\n");
    row_list_raise_opaque(i);
    print("row list_plus\n");
    row_list_plus(i);
    print("row list_plus_opaque\n");
    row_list_plus_opaque(i);
    print("row hash_plain\n");
    row_hash_plain(i);
    print("row hash_plain_opaque\n");
    row_hash_plain_opaque(i);
    print("row hash_written\n");
    row_hash_written(i);
    print("row hash_written_opaque\n");
    row_hash_written_opaque(i);
    print("row hash_argument\n");
    row_hash_argument(i);
    print("row hash_argument_opaque\n");
    row_hash_argument_opaque(i);
    print("row hash_receiver_same\n");
    row_hash_receiver_same(i);
    print("row hash_receiver_same_opaque\n");
    row_hash_receiver_same_opaque(i);
    print("row hash_argument_remove\n");
    row_hash_argument_remove(i);
    print("row hash_argument_remove_opaque\n");
    row_hash_argument_remove_opaque(i);
    print("row hash_argument_reference\n");
    row_hash_argument_reference(i);
    print("row hash_argument_reference_opaque\n");
    row_hash_argument_reference_opaque(i);
    print("row hash_literal\n");
    row_hash_literal(i);
    print("row hash_literal_opaque\n");
    row_hash_literal_opaque(i);
    print("row hash_hash_literal\n");
    row_hash_hash_literal(i);
    print("row hash_hash_literal_opaque\n");
    row_hash_hash_literal_opaque(i);
    print("row hash_receiver\n");
    row_hash_receiver(i);
    print("row hash_receiver_opaque\n");
    row_hash_receiver_opaque(i);
    print("row hash_receiver_argument\n");
    row_hash_receiver_argument(i);
    print("row hash_receiver_argument_opaque\n");
    row_hash_receiver_argument_opaque(i);
    print("row hash_equal\n");
    row_hash_equal(i);
    print("row hash_equal_opaque\n");
    row_hash_equal_opaque(i);
    print("row hash_raise\n");
    row_hash_raise(i);
    print("row hash_raise_opaque\n");
    row_hash_raise_opaque(i);
    print("row string_plain\n");
    row_string_plain(i);
    print("row string_plain_opaque\n");
    row_string_plain_opaque(i);
    print("row string_written\n");
    row_string_written(i);
    print("row string_written_opaque\n");
    row_string_written_opaque(i);
    print("row string_argument\n");
    row_string_argument(i);
    print("row string_argument_opaque\n");
    row_string_argument_opaque(i);
    print("row string_receiver_same\n");
    row_string_receiver_same(i);
    print("row string_receiver_same_opaque\n");
    row_string_receiver_same_opaque(i);
    print("row string_argument_remove\n");
    row_string_argument_remove(i);
    print("row string_argument_remove_opaque\n");
    row_string_argument_remove_opaque(i);
    print("row string_argument_reference\n");
    row_string_argument_reference(i);
    print("row string_argument_reference_opaque\n");
    row_string_argument_reference_opaque(i);
    print("row string_literal\n");
    row_string_literal(i);
    print("row string_literal_opaque\n");
    row_string_literal_opaque(i);
    print("row string_hash_literal\n");
    row_string_hash_literal(i);
    print("row string_hash_literal_opaque\n");
    row_string_hash_literal_opaque(i);
    print("row string_receiver\n");
    row_string_receiver(i);
    print("row string_receiver_opaque\n");
    row_string_receiver_opaque(i);
    print("row string_receiver_argument\n");
    row_string_receiver_argument(i);
    print("row string_receiver_argument_opaque\n");
    row_string_receiver_argument_opaque(i);
    print("row string_equal\n");
    row_string_equal(i);
    print("row string_equal_opaque\n");
    row_string_equal_opaque(i);
    print("row string_raise\n");
    row_string_raise(i);
    print("row string_raise_opaque\n");
    row_string_raise_opaque(i);
    print("row string_concat\n");
    row_string_concat(i);
    print("row string_concat_opaque\n");
    row_string_concat_opaque(i);
    print("row list_nothing_merge\n");
    row_list_nothing_merge(i);
    print("row list_nothing_merge_no_try\n");
    row_list_nothing_merge_no_try(i);
    print("row list_nothing_merge_opaque\n");
    row_list_nothing_merge_opaque(i);
    print("row list_nothing_merge_opaque_no_try\n");
    row_list_nothing_merge_opaque_no_try(i);
    print("row list_condition_merge\n");
    row_list_condition_merge(i);
    print("row list_condition_merge_no_try\n");
    row_list_condition_merge_no_try(i);
    print("row list_condition_merge_opaque\n");
    row_list_condition_merge_opaque(i);
    print("row list_condition_merge_opaque_no_try\n");
    row_list_condition_merge_opaque_no_try(i);
    print("row list_value_merge\n");
    row_list_value_merge(i);
    print("row list_value_merge_no_try\n");
    row_list_value_merge_no_try(i);
    print("row list_value_merge_opaque\n");
    row_list_value_merge_opaque(i);
    print("row list_value_merge_opaque_no_try\n");
    row_list_value_merge_opaque_no_try(i);
    print("row hash_nothing_merge\n");
    row_hash_nothing_merge(i);
    print("row hash_nothing_merge_no_try\n");
    row_hash_nothing_merge_no_try(i);
    print("row hash_nothing_merge_opaque\n");
    row_hash_nothing_merge_opaque(i);
    print("row hash_nothing_merge_opaque_no_try\n");
    row_hash_nothing_merge_opaque_no_try(i);
    print("row hash_condition_merge\n");
    row_hash_condition_merge(i);
    print("row hash_condition_merge_no_try\n");
    row_hash_condition_merge_no_try(i);
    print("row hash_condition_merge_opaque\n");
    row_hash_condition_merge_opaque(i);
    print("row hash_condition_merge_opaque_no_try\n");
    row_hash_condition_merge_opaque_no_try(i);
    print("row hash_value_merge\n");
    row_hash_value_merge(i);
    print("row hash_value_merge_no_try\n");
    row_hash_value_merge_no_try(i);
    print("row hash_value_merge_opaque\n");
    row_hash_value_merge_opaque(i);
    print("row hash_value_merge_opaque_no_try\n");
    row_hash_value_merge_opaque_no_try(i);
    print("row string_nothing_merge\n");
    row_string_nothing_merge(i);
    print("row string_nothing_merge_no_try\n");
    row_string_nothing_merge_no_try(i);
    print("row string_nothing_merge_opaque\n");
    row_string_nothing_merge_opaque(i);
    print("row string_nothing_merge_opaque_no_try\n");
    row_string_nothing_merge_opaque_no_try(i);
    print("row string_condition_merge\n");
    row_string_condition_merge(i);
    print("row string_condition_merge_no_try\n");
    row_string_condition_merge_no_try(i);
    print("row string_condition_merge_opaque\n");
    row_string_condition_merge_opaque(i);
    print("row string_condition_merge_opaque_no_try\n");
    row_string_condition_merge_opaque_no_try(i);
    print("row string_value_merge\n");
    row_string_value_merge(i);
    print("row string_value_merge_no_try\n");
    row_string_value_merge_no_try(i);
    print("row string_value_merge_opaque\n");
    row_string_value_merge_opaque(i);
    print("row string_value_merge_opaque_no_try\n");
    row_string_value_merge_opaque_no_try(i);
    print("row list_equal_destructor_raise\n");
    row_list_equal_destructor_raise(i);
    print("row list_equal_destructor_raise_no_try\n");
    row_list_equal_destructor_raise_no_try(i);
    print("row list_equal_loop\n");
    row_list_equal_loop(i);
    print("row list_argument_destructor_raise\n");
    row_list_argument_destructor_raise(i);
    print("row list_argument_destructor_raise_no_try\n");
    row_list_argument_destructor_raise_no_try(i);
    print("row list_argument_loop\n");
    row_list_argument_loop(i);
    print("row list_receiver_destructor_raise\n");
    row_list_receiver_destructor_raise(i);
    print("row list_receiver_destructor_raise_no_try\n");
    row_list_receiver_destructor_raise_no_try(i);
    print("row list_receiver_loop\n");
    row_list_receiver_loop(i);
    print("row list_size_destructor_raise\n");
    row_list_size_destructor_raise(i);
    print("row list_size_destructor_raise_no_try\n");
    row_list_size_destructor_raise_no_try(i);
    print("row list_size_loop\n");
    row_list_size_loop(i);
    print("row hash_equal_destructor_raise\n");
    row_hash_equal_destructor_raise(i);
    print("row hash_equal_destructor_raise_no_try\n");
    row_hash_equal_destructor_raise_no_try(i);
    print("row hash_equal_loop\n");
    row_hash_equal_loop(i);
    print("row hash_argument_destructor_raise\n");
    row_hash_argument_destructor_raise(i);
    print("row hash_argument_destructor_raise_no_try\n");
    row_hash_argument_destructor_raise_no_try(i);
    print("row hash_argument_loop\n");
    row_hash_argument_loop(i);
    print("row hash_receiver_destructor_raise\n");
    row_hash_receiver_destructor_raise(i);
    print("row hash_receiver_destructor_raise_no_try\n");
    row_hash_receiver_destructor_raise_no_try(i);
    print("row hash_receiver_loop\n");
    row_hash_receiver_loop(i);
    print("row hash_size_destructor_raise\n");
    row_hash_size_destructor_raise(i);
    print("row hash_size_destructor_raise_no_try\n");
    row_hash_size_destructor_raise_no_try(i);
    print("row hash_size_loop\n");
    row_hash_size_loop(i);
    print("row list_equal_argument_raise\n");
    row_list_equal_argument_raise(i);
    print("row list_equal_argument_raise_no_try\n");
    row_list_equal_argument_raise_no_try(i);
    print("row list_nothing_merge_destructor_raise\n");
    row_list_nothing_merge_destructor_raise(i);
    print("row list_nothing_merge_destructor_raise_no_try\n");
    row_list_nothing_merge_destructor_raise_no_try(i);
    print("row list_value_merge_destructor_raise\n");
    row_list_value_merge_destructor_raise(i);
    print("row list_value_merge_destructor_raise_no_try\n");
    row_list_value_merge_destructor_raise_no_try(i);
    print("row list_chain_merge\n");
    row_list_chain_merge(i);
    print("row list_chain_merge_no_try\n");
    row_list_chain_merge_no_try(i);
    print("row list_foreach_raise\n");
    row_list_foreach_raise(i);
    print("row list_foreach_raise_destructor_raise\n");
    row_list_foreach_raise_destructor_raise(i);
    print("row list_foreach_assign_raise\n");
    row_list_foreach_assign_raise(i);
    print("row list_foreach_assign_raise_destructor_raise\n");
    row_list_foreach_assign_raise_destructor_raise(i);
    print("row list_map_raise\n");
    row_list_map_raise(i);
    print("row list_map_raise_destructor_raise\n");
    row_list_map_raise_destructor_raise(i);
    print("row list_identical_destructor_raise\n");
    row_list_identical_destructor_raise(i);
    print("row list_not_identical_destructor_raise\n");
    row_list_not_identical_destructor_raise(i);
    print("row list_nothing_merge_loop\n");
    row_list_nothing_merge_loop(i);
    print("row list_nothing_merge_before_loop\n");
    row_list_nothing_merge_before_loop(i);
    print("row method\n");
    row_method(i, False);
    print("row method\n");
    row_method(i, True);
    print("row self_call\n");
    row_self_call(i, False);
    print("row self_call\n");
    row_self_call(i, True);
}
