#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a local that the function also assigns weakly holds a list or a hash itself, and an operator changes it in place: the
# second weak reference made from the local (x) shows every change, so a row fails if one store copies the container
# instead; weak-local-stores.qtest runs it in every execution mode; the argument is the number of rounds

%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings

our list<auto> other_list = (7, 8);
our hash<auto> other_hash = {"a": 7};

list<auto> sub make_list() {
    list<auto> l = ();
    for (int n = 1; n < 4; ++n) {
        push l, n;
    }
    return l;
}

hash<auto> sub make_hash() {
    hash<auto> h = {};
    h.a = 1;
    h.b = 1;
    h.l = make_list();
    return h;
}

string sub show(auto v) {
    switch (v.typeCode()) {
        case NT_LIST: return "(" + (map show($1), v).join(",") + ")";
        case NT_HASH: return "{" + (map $1.key + "=" + show($1.value), v.pairIterator()).join(",") + "}";
    }
    return sprintf("%y", v);
}

sub row_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = 2;
    printf("key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = 2;
    printf("key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_value_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w.b = 2);
    printf("key_value_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_value_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_value_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_value_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w.b = 2);
    printf("key_value_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_value_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_value_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w{j} = 2;
    printf("dynamic_key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w{j} = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w{j} = 2;
    printf("dynamic_key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w{j} = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_value_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w{j} = 2);
    printf("dynamic_key_value_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_value_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w{j} = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_value_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_value_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w{j} = 2);
    printf("dynamic_key_value_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_value_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w{j} = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_value_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[0] = 9;
    printf("index_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[0] = 9;
    printf("index_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_value_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w[0] = 9);
    printf("index_value_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_value_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_value_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_value_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = (w[0] = 9);
    printf("index_value_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_value_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_value_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_loop_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w.b = c;
    }
    printf("key_loop_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_loop_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w.b = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_loop_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_loop_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w.b = c;
    }
    printf("key_loop_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_loop_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w.b = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_loop_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_loop_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w{"k" + c} = c;
    }
    printf("dynamic_key_loop_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_loop_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w{"k" + c} = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_loop_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_loop_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w{"k" + c} = c;
    }
    printf("dynamic_key_loop_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_dynamic_key_loop_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w{"k" + c} = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("dynamic_key_loop_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_loop_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w[0] = c;
    }
    printf("index_loop_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_loop_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w[0] = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_loop_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_loop_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    for (int c = 0; c < 100; ++c) {
        w[0] = c;
    }
    printf("index_loop_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_index_loop_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        for (int c = 0; c < 100; ++c) {
            w[0] = c;
        }
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("index_loop_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_member_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = w.a + 1;
    printf("key_from_member_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_member_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = w.a + 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_from_member_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_member_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = w.a + 1;
    printf("key_from_member_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_member_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = w.a + 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_from_member_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_dynamic_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = w{k} + 1;
    printf("key_from_dynamic_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_dynamic_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = w{k} + 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_from_dynamic_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_dynamic_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.b = w{k} + 1;
    printf("key_from_dynamic_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_from_dynamic_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.b = w{k} + 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_from_dynamic_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_strong_holder_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w;
    w.b = 2;
    printf("key_strong_holder_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_strong_holder_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w;
        w.b = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_strong_holder_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_strong_holder_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w;
    w.b = 2;
    printf("key_strong_holder_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_key_strong_holder_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w;
        w.b = 2;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("key_strong_holder_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w{k} + (w.b = 2);
    printf("left_operand_hash_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w{k} + (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_hash_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w{k} + (w.b = 2);
    printf("left_operand_hash_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w{k} + (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_hash_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w{k} + (w.b = 2);
    printf("left_operand_hash_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w{k} + (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_hash_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w{k} + (w.b = 2);
    printf("left_operand_hash_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_hash_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w{k} + (w.b = 2);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_hash_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w[i] + (w[0] = 9);
    printf("left_operand_list_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w[i] + (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_list_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w[i] + (w[0] = 9);
    printf("left_operand_list_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w[i] + (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_list_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w[i] + (w[0] = 9);
    printf("left_operand_list_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w[i] + (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_list_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = w[i] + (w[0] = 9);
    printf("left_operand_list_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_left_operand_list_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = w[i] + (w[0] = 9);
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("left_operand_list_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w[i], 1, 9;
    printf("splice_offset_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w[i], 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_offset_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w[i], 1, 9;
    printf("splice_offset_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w[i], 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_offset_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w[i], 1, 9;
    printf("splice_offset_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w[i], 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_offset_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w[i], 1, 9;
    printf("splice_offset_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_offset_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w[i], 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_offset_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 0, w[i], 9;
    printf("splice_length_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 0, w[i], 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_length_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 0, w[i], 9;
    printf("splice_length_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 0, w[i], 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_length_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 0, w[i], 9;
    printf("splice_length_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 0, w[i], 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_length_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 0, w[i], 9;
    printf("splice_length_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_length_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 0, w[i], 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_length_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 1, 1, w[i];
    printf("splice_new_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 1, 1, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_new_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 1, 1, w[i];
    printf("splice_new_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 1, 1, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_new_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 1, 1, w[i];
    printf("splice_new_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 1, 1, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_new_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, 1, 1, w[i];
    printf("splice_new_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_new_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, 1, 1, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_new_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w.size() - 1, 1, 9;
    printf("splice_size_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w.size() - 1, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_size_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w.size() - 1, 1, 9;
    printf("splice_size_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w.size() - 1, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_size_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w.size() - 1, 1, 9;
    printf("splice_size_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w.size() - 1, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_size_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w, w.size() - 1, 1, 9;
    printf("splice_size_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_size_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w, w.size() - 1, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_size_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w.l, w{k}, 1, 9;
    printf("splice_member_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w.l, w{k}, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_member_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w.l, w{k}, 1, 9;
    printf("splice_member_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w.l, w{k}, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_member_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w.l, w{k}, 1, 9;
    printf("splice_member_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w.l, w{k}, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_member_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    splice w.l, w{k}, 1, 9;
    printf("splice_member_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_splice_member_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        splice w.l, w{k}, 1, 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("splice_member_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, w[i], 1;
    printf("extract_offset_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, w[i], 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_offset_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, w[i], 1;
    printf("extract_offset_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, w[i], 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_offset_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, w[i], 1;
    printf("extract_offset_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, w[i], 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_offset_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, w[i], 1;
    printf("extract_offset_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_offset_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, w[i], 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_offset_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, 0, w[i];
    printf("extract_length_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, 0, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_length_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, 0, w[i];
    printf("extract_length_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, 0, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_length_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, 0, w[i];
    printf("extract_length_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, 0, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_length_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w, 0, w[i];
    printf("extract_length_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_length_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w, 0, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_length_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w.l, w{k}, 1;
    printf("extract_member_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w.l, w{k}, 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_member_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w.l, w{k}, 1;
    printf("extract_member_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w.l, w{k}, 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_member_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w.l, w{k}, 1;
    printf("extract_member_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w.l, w{k}, 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_member_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = extract w.l, w{k}, 1;
    printf("extract_member_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_extract_member_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = extract w.l, w{k}, 1;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("extract_member_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += 5;
    printf("compound_key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += 5;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += 5;
    printf("compound_key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += 5;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += 5;
    printf("compound_key_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += 5;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_key_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += 5;
    printf("compound_key_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_key_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += 5;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_key_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a++;
    printf("increment_key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a++;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("increment_key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a++;
    printf("increment_key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a++;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("increment_key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a++;
    printf("increment_key_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a++;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("increment_key_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a++;
    printf("increment_key_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_increment_key_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a++;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("increment_key_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += w{k};
    printf("compound_from_same_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += w{k};
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_from_same_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += w{k};
    printf("compound_from_same_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += w{k};
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_from_same_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += w{k};
    printf("compound_from_same_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += w{k};
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_from_same_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.a += w{k};
    printf("compound_from_same_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_compound_from_same_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.a += w{k};
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("compound_from_same_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.l[0] = 9;
    printf("nested_index_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.l[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("nested_index_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.l[0] = 9;
    printf("nested_index_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.l[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("nested_index_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.l[0] = 9;
    printf("nested_index_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.l[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("nested_index_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    w.l[0] = 9;
    printf("nested_index_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_nested_index_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w.l[0] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("nested_index_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[i] = 9;
    printf("computed_index_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[i] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("computed_index_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[i] = 9;
    printf("computed_index_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[i] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("computed_index_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[i] = 9;
    printf("computed_index_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[i] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("computed_index_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    w[i] = 9;
    printf("computed_index_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_computed_index_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        w[i] = 9;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("computed_index_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w.size();
    printf("push_size_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w.size();
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_size_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w.size();
    printf("push_size_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w.size();
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_size_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w.size();
    printf("push_size_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w.size();
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_size_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w.size();
    printf("push_size_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_size_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w.size();
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_size_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w[i];
    printf("push_element_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_element_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w[i];
    printf("push_element_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_element_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w[i];
    printf("push_element_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_element_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    push w, w[i];
    printf("push_element_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_push_element_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        push w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("push_element_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    unshift w, w[i];
    printf("unshift_element_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        unshift w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("unshift_element_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    unshift w, w[i];
    printf("unshift_element_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        unshift w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("unshift_element_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    unshift w, w[i];
    printf("unshift_element_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        unshift w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("unshift_element_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    unshift w, w[i];
    printf("unshift_element_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_unshift_element_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        unshift w, w[i];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("unshift_element_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = pop w;
    printf("pop_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = pop w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("pop_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = pop w;
    printf("pop_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = pop w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("pop_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = pop w;
    printf("pop_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = pop w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("pop_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = pop w;
    printf("pop_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_pop_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = pop w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("pop_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = shift w;
    printf("shift_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = shift w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("shift_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = shift w;
    printf("shift_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = shift w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("shift_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = shift w;
    printf("shift_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = shift w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("shift_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = shift w;
    printf("shift_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_shift_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = shift w;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("shift_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w.b;
    printf("remove_key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w.b;
    printf("remove_key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w.b;
    printf("remove_key_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_key_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w.b;
    printf("remove_key_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_key_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_key_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_typed(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    delete w.b;
    printf("delete_key_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_typed_try(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        delete w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("delete_key_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_typed_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    delete w.b;
    printf("delete_key_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_typed_try_opaque(int n, string k, string j, int i) {
    hash<auto> w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        delete w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("delete_key_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_auto(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    delete w.b;
    printf("delete_key_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_auto_try(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w := other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        delete w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("delete_key_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_auto_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    delete w.b;
    printf("delete_key_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_delete_key_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_hash();
    if (n < 0) {
        w @= other_hash;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        delete w.b;
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("delete_key_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_typed(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w[0..1];
    printf("remove_range_typed %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_typed_try(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w[0..1];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_range_typed_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_typed_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w[0..1];
    printf("remove_range_typed_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_typed_try_opaque(int n, string k, string j, int i) {
    list<auto> w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w[0..1];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_range_typed_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_auto(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w[0..1];
    printf("remove_range_auto %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_auto_try(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w := other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w[0..1];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_range_auto_try %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_auto_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    v = remove w[0..1];
    printf("remove_range_auto_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

sub row_remove_range_auto_try_opaque(int n, string k, string j, int i) {
    auto w = make_list();
    if (n < 0) {
        w @= other_list;
    }
    auto x;
    x := w;
    auto v = 0;
    try {
        v = remove w[0..1];
    } catch (hash<ExceptionInfo> ex) {
        printf("raised %s: %s\n", ex.err, ex.desc);
    }
    printf("remove_range_auto_try_opaque %s | %s | %s\n", show(v), show(w), show(x));
}

int rounds = ARGV[0].toInt();
for (int r = 1; r <= rounds; ++r) {
    row_key_typed(r, "a", "b", 0);
    row_key_typed_try(r, "a", "b", 0);
    row_key_typed_opaque(r, "a", "b", 0);
    row_key_typed_try_opaque(r, "a", "b", 0);
    row_key_value_typed(r, "a", "b", 0);
    row_key_value_typed_try(r, "a", "b", 0);
    row_key_value_typed_opaque(r, "a", "b", 0);
    row_key_value_typed_try_opaque(r, "a", "b", 0);
    row_dynamic_key_typed(r, "a", "b", 0);
    row_dynamic_key_typed_try(r, "a", "b", 0);
    row_dynamic_key_typed_opaque(r, "a", "b", 0);
    row_dynamic_key_typed_try_opaque(r, "a", "b", 0);
    row_dynamic_key_value_typed(r, "a", "b", 0);
    row_dynamic_key_value_typed_try(r, "a", "b", 0);
    row_dynamic_key_value_typed_opaque(r, "a", "b", 0);
    row_dynamic_key_value_typed_try_opaque(r, "a", "b", 0);
    row_index_typed(r, "a", "b", 0);
    row_index_typed_try(r, "a", "b", 0);
    row_index_typed_opaque(r, "a", "b", 0);
    row_index_typed_try_opaque(r, "a", "b", 0);
    row_index_value_typed(r, "a", "b", 0);
    row_index_value_typed_try(r, "a", "b", 0);
    row_index_value_typed_opaque(r, "a", "b", 0);
    row_index_value_typed_try_opaque(r, "a", "b", 0);
    row_key_loop_typed(r, "a", "b", 0);
    row_key_loop_typed_try(r, "a", "b", 0);
    row_key_loop_typed_opaque(r, "a", "b", 0);
    row_key_loop_typed_try_opaque(r, "a", "b", 0);
    row_dynamic_key_loop_typed(r, "a", "b", 0);
    row_dynamic_key_loop_typed_try(r, "a", "b", 0);
    row_dynamic_key_loop_typed_opaque(r, "a", "b", 0);
    row_dynamic_key_loop_typed_try_opaque(r, "a", "b", 0);
    row_index_loop_typed(r, "a", "b", 0);
    row_index_loop_typed_try(r, "a", "b", 0);
    row_index_loop_typed_opaque(r, "a", "b", 0);
    row_index_loop_typed_try_opaque(r, "a", "b", 0);
    row_key_from_member_typed(r, "a", "b", 0);
    row_key_from_member_typed_try(r, "a", "b", 0);
    row_key_from_member_typed_opaque(r, "a", "b", 0);
    row_key_from_member_typed_try_opaque(r, "a", "b", 0);
    row_key_from_dynamic_typed(r, "a", "b", 0);
    row_key_from_dynamic_typed_try(r, "a", "b", 0);
    row_key_from_dynamic_typed_opaque(r, "a", "b", 0);
    row_key_from_dynamic_typed_try_opaque(r, "a", "b", 0);
    row_key_strong_holder_typed(r, "a", "b", 0);
    row_key_strong_holder_typed_try(r, "a", "b", 0);
    row_key_strong_holder_typed_opaque(r, "a", "b", 0);
    row_key_strong_holder_typed_try_opaque(r, "a", "b", 0);
    row_left_operand_hash_typed(r, "a", "b", 0);
    row_left_operand_hash_typed_try(r, "a", "b", 0);
    row_left_operand_hash_typed_opaque(r, "a", "b", 0);
    row_left_operand_hash_typed_try_opaque(r, "a", "b", 0);
    row_left_operand_hash_auto(r, "a", "b", 0);
    row_left_operand_hash_auto_try(r, "a", "b", 0);
    row_left_operand_hash_auto_opaque(r, "a", "b", 0);
    row_left_operand_hash_auto_try_opaque(r, "a", "b", 0);
    row_left_operand_list_typed(r, "a", "b", 0);
    row_left_operand_list_typed_try(r, "a", "b", 0);
    row_left_operand_list_typed_opaque(r, "a", "b", 0);
    row_left_operand_list_typed_try_opaque(r, "a", "b", 0);
    row_left_operand_list_auto(r, "a", "b", 0);
    row_left_operand_list_auto_try(r, "a", "b", 0);
    row_left_operand_list_auto_opaque(r, "a", "b", 0);
    row_left_operand_list_auto_try_opaque(r, "a", "b", 0);
    row_splice_offset_typed(r, "a", "b", 0);
    row_splice_offset_typed_try(r, "a", "b", 0);
    row_splice_offset_typed_opaque(r, "a", "b", 0);
    row_splice_offset_typed_try_opaque(r, "a", "b", 0);
    row_splice_offset_auto(r, "a", "b", 0);
    row_splice_offset_auto_try(r, "a", "b", 0);
    row_splice_offset_auto_opaque(r, "a", "b", 0);
    row_splice_offset_auto_try_opaque(r, "a", "b", 0);
    row_splice_length_typed(r, "a", "b", 0);
    row_splice_length_typed_try(r, "a", "b", 0);
    row_splice_length_typed_opaque(r, "a", "b", 0);
    row_splice_length_typed_try_opaque(r, "a", "b", 0);
    row_splice_length_auto(r, "a", "b", 0);
    row_splice_length_auto_try(r, "a", "b", 0);
    row_splice_length_auto_opaque(r, "a", "b", 0);
    row_splice_length_auto_try_opaque(r, "a", "b", 0);
    row_splice_new_typed(r, "a", "b", 0);
    row_splice_new_typed_try(r, "a", "b", 0);
    row_splice_new_typed_opaque(r, "a", "b", 0);
    row_splice_new_typed_try_opaque(r, "a", "b", 0);
    row_splice_new_auto(r, "a", "b", 0);
    row_splice_new_auto_try(r, "a", "b", 0);
    row_splice_new_auto_opaque(r, "a", "b", 0);
    row_splice_new_auto_try_opaque(r, "a", "b", 0);
    row_splice_size_typed(r, "a", "b", 0);
    row_splice_size_typed_try(r, "a", "b", 0);
    row_splice_size_typed_opaque(r, "a", "b", 0);
    row_splice_size_typed_try_opaque(r, "a", "b", 0);
    row_splice_size_auto(r, "a", "b", 0);
    row_splice_size_auto_try(r, "a", "b", 0);
    row_splice_size_auto_opaque(r, "a", "b", 0);
    row_splice_size_auto_try_opaque(r, "a", "b", 0);
    row_splice_member_typed(r, "a", "b", 0);
    row_splice_member_typed_try(r, "a", "b", 0);
    row_splice_member_typed_opaque(r, "a", "b", 0);
    row_splice_member_typed_try_opaque(r, "a", "b", 0);
    row_splice_member_auto(r, "a", "b", 0);
    row_splice_member_auto_try(r, "a", "b", 0);
    row_splice_member_auto_opaque(r, "a", "b", 0);
    row_splice_member_auto_try_opaque(r, "a", "b", 0);
    row_extract_offset_typed(r, "a", "b", 0);
    row_extract_offset_typed_try(r, "a", "b", 0);
    row_extract_offset_typed_opaque(r, "a", "b", 0);
    row_extract_offset_typed_try_opaque(r, "a", "b", 0);
    row_extract_offset_auto(r, "a", "b", 0);
    row_extract_offset_auto_try(r, "a", "b", 0);
    row_extract_offset_auto_opaque(r, "a", "b", 0);
    row_extract_offset_auto_try_opaque(r, "a", "b", 0);
    row_extract_length_typed(r, "a", "b", 0);
    row_extract_length_typed_try(r, "a", "b", 0);
    row_extract_length_typed_opaque(r, "a", "b", 0);
    row_extract_length_typed_try_opaque(r, "a", "b", 0);
    row_extract_length_auto(r, "a", "b", 0);
    row_extract_length_auto_try(r, "a", "b", 0);
    row_extract_length_auto_opaque(r, "a", "b", 0);
    row_extract_length_auto_try_opaque(r, "a", "b", 0);
    row_extract_member_typed(r, "a", "b", 0);
    row_extract_member_typed_try(r, "a", "b", 0);
    row_extract_member_typed_opaque(r, "a", "b", 0);
    row_extract_member_typed_try_opaque(r, "a", "b", 0);
    row_extract_member_auto(r, "a", "b", 0);
    row_extract_member_auto_try(r, "a", "b", 0);
    row_extract_member_auto_opaque(r, "a", "b", 0);
    row_extract_member_auto_try_opaque(r, "a", "b", 0);
    row_compound_key_typed(r, "a", "b", 0);
    row_compound_key_typed_try(r, "a", "b", 0);
    row_compound_key_typed_opaque(r, "a", "b", 0);
    row_compound_key_typed_try_opaque(r, "a", "b", 0);
    row_compound_key_auto(r, "a", "b", 0);
    row_compound_key_auto_try(r, "a", "b", 0);
    row_compound_key_auto_opaque(r, "a", "b", 0);
    row_compound_key_auto_try_opaque(r, "a", "b", 0);
    row_increment_key_typed(r, "a", "b", 0);
    row_increment_key_typed_try(r, "a", "b", 0);
    row_increment_key_typed_opaque(r, "a", "b", 0);
    row_increment_key_typed_try_opaque(r, "a", "b", 0);
    row_increment_key_auto(r, "a", "b", 0);
    row_increment_key_auto_try(r, "a", "b", 0);
    row_increment_key_auto_opaque(r, "a", "b", 0);
    row_increment_key_auto_try_opaque(r, "a", "b", 0);
    row_compound_from_same_typed(r, "a", "b", 0);
    row_compound_from_same_typed_try(r, "a", "b", 0);
    row_compound_from_same_typed_opaque(r, "a", "b", 0);
    row_compound_from_same_typed_try_opaque(r, "a", "b", 0);
    row_compound_from_same_auto(r, "a", "b", 0);
    row_compound_from_same_auto_try(r, "a", "b", 0);
    row_compound_from_same_auto_opaque(r, "a", "b", 0);
    row_compound_from_same_auto_try_opaque(r, "a", "b", 0);
    row_nested_index_typed(r, "a", "b", 0);
    row_nested_index_typed_try(r, "a", "b", 0);
    row_nested_index_typed_opaque(r, "a", "b", 0);
    row_nested_index_typed_try_opaque(r, "a", "b", 0);
    row_nested_index_auto(r, "a", "b", 0);
    row_nested_index_auto_try(r, "a", "b", 0);
    row_nested_index_auto_opaque(r, "a", "b", 0);
    row_nested_index_auto_try_opaque(r, "a", "b", 0);
    row_computed_index_typed(r, "a", "b", 0);
    row_computed_index_typed_try(r, "a", "b", 0);
    row_computed_index_typed_opaque(r, "a", "b", 0);
    row_computed_index_typed_try_opaque(r, "a", "b", 0);
    row_computed_index_auto(r, "a", "b", 0);
    row_computed_index_auto_try(r, "a", "b", 0);
    row_computed_index_auto_opaque(r, "a", "b", 0);
    row_computed_index_auto_try_opaque(r, "a", "b", 0);
    row_push_size_typed(r, "a", "b", 0);
    row_push_size_typed_try(r, "a", "b", 0);
    row_push_size_typed_opaque(r, "a", "b", 0);
    row_push_size_typed_try_opaque(r, "a", "b", 0);
    row_push_size_auto(r, "a", "b", 0);
    row_push_size_auto_try(r, "a", "b", 0);
    row_push_size_auto_opaque(r, "a", "b", 0);
    row_push_size_auto_try_opaque(r, "a", "b", 0);
    row_push_element_typed(r, "a", "b", 0);
    row_push_element_typed_try(r, "a", "b", 0);
    row_push_element_typed_opaque(r, "a", "b", 0);
    row_push_element_typed_try_opaque(r, "a", "b", 0);
    row_push_element_auto(r, "a", "b", 0);
    row_push_element_auto_try(r, "a", "b", 0);
    row_push_element_auto_opaque(r, "a", "b", 0);
    row_push_element_auto_try_opaque(r, "a", "b", 0);
    row_unshift_element_typed(r, "a", "b", 0);
    row_unshift_element_typed_try(r, "a", "b", 0);
    row_unshift_element_typed_opaque(r, "a", "b", 0);
    row_unshift_element_typed_try_opaque(r, "a", "b", 0);
    row_unshift_element_auto(r, "a", "b", 0);
    row_unshift_element_auto_try(r, "a", "b", 0);
    row_unshift_element_auto_opaque(r, "a", "b", 0);
    row_unshift_element_auto_try_opaque(r, "a", "b", 0);
    row_pop_typed(r, "a", "b", 0);
    row_pop_typed_try(r, "a", "b", 0);
    row_pop_typed_opaque(r, "a", "b", 0);
    row_pop_typed_try_opaque(r, "a", "b", 0);
    row_pop_auto(r, "a", "b", 0);
    row_pop_auto_try(r, "a", "b", 0);
    row_pop_auto_opaque(r, "a", "b", 0);
    row_pop_auto_try_opaque(r, "a", "b", 0);
    row_shift_typed(r, "a", "b", 0);
    row_shift_typed_try(r, "a", "b", 0);
    row_shift_typed_opaque(r, "a", "b", 0);
    row_shift_typed_try_opaque(r, "a", "b", 0);
    row_shift_auto(r, "a", "b", 0);
    row_shift_auto_try(r, "a", "b", 0);
    row_shift_auto_opaque(r, "a", "b", 0);
    row_shift_auto_try_opaque(r, "a", "b", 0);
    row_remove_key_typed(r, "a", "b", 0);
    row_remove_key_typed_try(r, "a", "b", 0);
    row_remove_key_typed_opaque(r, "a", "b", 0);
    row_remove_key_typed_try_opaque(r, "a", "b", 0);
    row_remove_key_auto(r, "a", "b", 0);
    row_remove_key_auto_try(r, "a", "b", 0);
    row_remove_key_auto_opaque(r, "a", "b", 0);
    row_remove_key_auto_try_opaque(r, "a", "b", 0);
    row_delete_key_typed(r, "a", "b", 0);
    row_delete_key_typed_try(r, "a", "b", 0);
    row_delete_key_typed_opaque(r, "a", "b", 0);
    row_delete_key_typed_try_opaque(r, "a", "b", 0);
    row_delete_key_auto(r, "a", "b", 0);
    row_delete_key_auto_try(r, "a", "b", 0);
    row_delete_key_auto_opaque(r, "a", "b", 0);
    row_delete_key_auto_try_opaque(r, "a", "b", 0);
    row_remove_range_typed(r, "a", "b", 0);
    row_remove_range_typed_try(r, "a", "b", 0);
    row_remove_range_typed_opaque(r, "a", "b", 0);
    row_remove_range_typed_try_opaque(r, "a", "b", 0);
    row_remove_range_auto(r, "a", "b", 0);
    row_remove_range_auto_try(r, "a", "b", 0);
    row_remove_range_auto_opaque(r, "a", "b", 0);
    row_remove_range_auto_try_opaque(r, "a", "b", 0);
}
