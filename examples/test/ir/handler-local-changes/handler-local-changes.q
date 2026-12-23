#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# qore#9848: changes that on_error, on_exit and on_success handlers make to the local variables of their function;
# handler-local-changes.qtest runs it in every execution mode, where its output must be that of the AST interpreter

%modern
%disable-all-warnings

class O {
    public {
        hash<auto> m;
        auto v;
        string n;
    }

    constructor(string n1) {
        n = n1;
    }

    destructor() {
        printf("~%s\n", n);
    }
}

hashdecl HD {
    int a = 1;
    *string b;
}

class M {
    public {
        hash<auto> mm;
    }

    me() {
        hash<auto> h;
        on_error {
            h.x = "1";
            mm = h;
        }
        throw "E";
    }

    static sme() {
        hash<auto> h;
        on_error {
            h.x = "1";
            printf("static %y\n", h);
        }
        throw "E";
    }
}

sub ro(reference<auto> r) {
    r = "by-ref";
}

sub t_const_key() {
    hash<auto> h;
    on_error {
        h.x = "1";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_dyn_key() {
    hash<auto> h;
    string k = "k";
    on_error {
        h{k} = "1";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_list_idx() {
    list<auto> l;
    on_error {
        l[1] = "1";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_list_filled() {
    list<auto!> l = (1, 2);
    on_error {
        l[1] = "1";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_list_dyn() {
    list<auto!> l = (1, 2);
    int i = 2;
    on_error {
        l[i] = "1";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_typed_hash() {
    hash<string, int> h;
    on_error {
        h.x = 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_typed_list() {
    list<int> l;
    on_error {
        l[0] = 1;
        printf("%y\n", l);
    }
    throw "E";
}

sub t_hashdecl() {
    hash<HD> h();
    on_error {
        h.a = 5;
        h.b = "z";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_auto_hash() {
    auto h = {"a": 1};
    on_error {
        h.x = 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_auto_list() {
    auto h = (1, 2);
    on_error {
        h[1] = 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_opt_hash() {
    *hash<auto> h;
    on_error {
        h.x = 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_any_unset() {
    auto h;
    on_error {
        h.x = 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_object() {
    O o("obj");
    on_error {
        o.m = {"x": 1};
        o.v = 2;
        printf("%y %y\n", o.m, o.v);
    }
    throw "E";
}

sub t_object_member_elem() {
    O o("obj");
    on_error {
        o.m.x = 1;
        printf("%y\n", o.m);
    }
    throw "E";
}

sub t_plus_eq() {
    hash<auto> h = {"x": 1};
    on_error {
        h.x += 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_plus_eq_unset() {
    hash<auto> h;
    on_error {
        h.x += 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_plus_eq_dyn() {
    hash<auto> h = {"x": 1};
    string k = "x";
    on_error {
        h{k} += 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_plus_eq_list() {
    list<auto> l = (1, 2);
    on_error {
        l[0] += 5;
        printf("%y\n", l);
    }
    throw "E";
}

sub t_plus_eq_str() {
    hash<auto> h = {"x": "a"};
    on_error {
        h.x += "b";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_minus_eq() {
    hash<string, int> h = {"x": 1};
    on_error {
        h.x -= 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_mul_eq() {
    hash<string, int> h = {"x": 2};
    on_error {
        h.x *= 5;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_whole_plus() {
    hash<auto> h = {"x": 2};
    on_error {
        h += {"y": 1};
        printf("%y\n", h);
    }
    throw "E";
}

sub t_whole_list_plus() {
    list<auto> h = (1,);
    on_error {
        h += 2;
        h += (3, 4);
        printf("%y\n", h);
    }
    throw "E";
}

sub t_incr() {
    hash<auto> h = {"x": 2};
    on_error {
        h.x++;
        ++h.x;
        h.y++;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_decr_list() {
    list<int> h = (1, 2);
    on_error {
        h[1]--;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_delete_key() {
    hash<auto> h = {"x": 2, "y": 3};
    on_error {
        delete h.x;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_remove_key() {
    hash<auto> h = {"x": 2, "y": 3};
    on_error {
        auto r = remove h.x;
        printf("%y %y\n", r, h);
    }
    throw "E";
}

sub t_delete_whole() {
    hash<auto> h = {"x": 2, "y": 3};
    on_error {
        delete h;
        h.z = 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_push() {
    list<auto> l;
    on_error {
        push l, 1;
        push l, "2";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_push_elem() {
    hash<auto> h;
    on_error {
        push h.l, 1;
        push h.l, 2;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_unshift_pop() {
    list<auto> l = (1, 2);
    on_error {
        unshift l, 0;
        auto p = pop l;
        auto s = shift l;
        printf("%y %y %y\n", l, p, s);
    }
    throw "E";
}

sub t_splice() {
    list<auto!> l = (1, 2, 3);
    on_error {
        splice l, 1, 1, ("a", "b");
        printf("%y\n", l);
    }
    throw "E";
}

sub t_extract() {
    list<auto> l = (1, 2, 3);
    on_error {
        auto x = extract l, 1, 1;
        printf("%y %y\n", x, l);
    }
    throw "E";
}

sub t_splice_str() {
    string l = "abc";
    on_error {
        splice l, 1, 1, "zz";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_binary() {
    binary b = <0102>;
    on_error {
        b += <0304>;
        printf("%y\n", b);
    }
    throw "E";
}

sub t_binary_splice() {
    binary b = <010203>;
    on_error {
        splice b, 1, 1;
        printf("%y\n", b);
    }
    throw "E";
}

sub t_string_plus() {
    string b = "a";
    on_error {
        b += "c";
        printf("%y\n", b);
    }
    throw "E";
}

sub t_int_plus() {
    int b = 1;
    on_error {
        b += 3;
        b++;
        printf("%y\n", b);
    }
    throw "E";
}

sub t_ref_elem() {
    hash<auto!> h = {"x": 2};
    on_error {
        ro(\h.x);
        printf("%y\n", h);
    }
    throw "E";
}

sub t_ref_elem_unset() {
    hash<auto> h;
    on_error {
        ro(\h.x);
        h.y = 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_ref_foreach() {
    list<auto!> l = (1, 2);
    on_error {
        foreach auto i in (\l) {
            i = i + 1;
        }
        l[0] = "z";
        printf("%y\n", l);
    }
    throw "E";
}

sub t_foreach_var() {
    hash<auto> h;
    on_error {
        foreach h in ({"a": 1}, {"a": 2}) {
            h.x = 1;
            printf("%y\n", h);
        }
    }
    throw "E";
}

sub t_multi_assign() {
    hash<auto> h;
    list<auto> l;
    on_error {
        (h.a, l[1]) = (1, 2);
        printf("%y %y\n", h, l);
    }
    throw "E";
}

sub t_assign_expr() {
    hash<auto> h;
    on_error {
        auto r = (h.x = "1");
        printf("%y %y\n", r, h);
    }
    throw "E";
}

sub t_self_nest() {
    hash<auto!> h = {"a": 1};
    on_error {
        h.h = h;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_alias() {
    hash<auto> h = {"a": 1};
    hash<auto> g = h;
    on_error {
        h.x = 1;
        printf("%y %y\n", h, g);
        g.y = 1;
        printf("%y %y\n", h, g);
    }
    throw "E";
}

sub t_slice() {
    hash<auto> h = {"a": 1};
    on_error {
        h += {"b": 1, "c": 2};
        h -= "a";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_nested_key() {
    hash<auto> h;
    on_error {
        h.a.b = 1;
        h.a.c = 2;
        h.z = 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_nested_block() {
    hash<auto> h;
    {
        hash<auto> i;
        on_error {
            i.x = 1;
            h.x = 2;
            printf("%y %y\n", i, h);
        }
        throw "E";
    }
}

sub t_nested_handler() {
    hash<auto> h;
    on_error {
        on_error {
            h.y = 1;
            printf("in %y\n", h);
        }
        h.x = 1;
        printf("out %y\n", h);
        throw "E";
    }
    throw "E";
}

sub t_nested_exit() {
    hash<auto> h;
    on_error {
        on_exit {
            h.y = 1;
            printf("in %y\n", h);
        }
        h.x = 1;
        printf("out %y\n", h);
    }
    throw "E";
}

sub t_two_handlers() {
    hash<auto> h;
    on_error {
        printf("last %y\n", h);
    }
    on_error {
        h.x = 1;
    }
    on_error {
        h.y = 1;
    }
    throw "E";
}

sub t_exit_reads() {
    hash<auto> h;
    on_exit {
        printf("last %y\n", h);
    }
    on_error {
        h.x = 1;
    }
    throw "E";
}

sub t_if_in_handler() {
    hash<auto> h;
    bool b = True;
    on_error {
        if (b) {
            h.x = 1;
        } else {
            h.y = 1;
        }
        printf("%y\n", h);
    }
    throw "E";
}

sub t_loop_in_handler() {
    hash<auto> h;
    list<auto> l;
    on_error {
        for (int i = 0; i < 3; ++i) {
            h{i} = i;
            l[i] = i * 2;
        }
        printf("%y %y\n", h, l);
    }
    throw "E";
}

sub t_try_in_handler() {
    hash<auto> h;
    on_error {
        try {
            h.x = 1;
            throw "X";
        } catch () {
            h.y = 1;
        }
        printf("%y\n", h);
    }
    throw "E";
}

sub t_in_loop() {
    hash<auto> h;
    for (int i = 0; i < 3; ++i) {
        try {
            on_error {
                h{i} = i;
            }
            throw "E";
        } catch () {}
    }
    printf("%y\n", h);
    throw "E";
}

sub t_loop_local() {
    for (int i = 0; i < 3; ++i) {
        hash<auto> h;
        try {
            on_error {
                h{i} = i;
                printf("%y\n", h);
            }
            throw "E";
        } catch () {}
    }
    throw "E";
}

sub t_caught() {
    hash<auto> h;
    try {
        on_error {
            h.x = 1;
        }
        throw "E";
    } catch () {
        printf("%y\n", h);
    }
    throw "E";
}

sub t_caught_after() {
    hash<auto> h;
    try {
        on_error {
            h.x = 1;
        }
        throw "E";
    } catch () {
    }
    printf("%y\n", h);
    h.y = 1;
    printf("%y\n", h);
    throw "E";
}

sub t_return_in_handler() {
    code c = auto sub () {
        hash<auto> h;
        on_error {
            h.x = 1;
            return h;
        }
        throw "E";
    };
    try {
        printf("%y\n", c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s\n", ex.err);
    }
    throw "E";
}

sub t_rethrow() {
    hash<auto> h;
    on_error {
        h.x = 1;
        printf("%y\n", h);
        rethrow;
    }
    throw "E";
}

sub t_throw_in_handler() {
    hash<auto> h;
    on_exit {
        printf("%y\n", h);
    }
    on_error {
        h.x = 1;
        throw "F";
    }
    throw "E";
}

sub t_closure_bound() {
    hash<auto> h;
    code c = sub () {
        h.c = 1;
    };
    on_error {
        h.x = 1;
        c();
        printf("%y\n", h);
    }
    throw "E";
}

sub t_closure_in_handler() {
    hash<auto> h;
    on_error {
        h.x = 1;
        code c = sub () {
            h.c = 1;
        };
        c();
        printf("%y\n", h);
    }
    throw "E";
}

sub t_param() {
    code c = sub (hash<auto> h) {
        on_error {
            h.x = 1;
            printf("%y\n", h);
        }
        throw "E";
    };
    c({"a": 1});
}

sub t_method() {
    M m();
    try {
        m.me();
    } catch () {} printf("%y\n", m.mm);
    throw "E";
}

sub t_static_method() {
    M::sme();
}

sub t_exit_exc() {
    hash<auto> h;
    on_exit {
        h.x = "1";
        printf("%y\n", h);
    }
    throw "E";
}

sub t_exit_norm() {
    hash<auto> h;
    list<auto> l;
    on_exit {
        h.x = "1";
        l[1] = 1;
        printf("%y %y\n", h, l);
    }
}

sub t_success() {
    hash<auto> h;
    list<auto> l;
    on_success {
        h.x = "1";
        l[1] = 1;
        printf("%y %y\n", h, l);
    }
}

sub t_error_and_exit() {
    hash<auto> h;
    on_exit {
        h.e = 1;
        printf("%y\n", h);
    }
    on_error {
        h.x = 1;
    }
    on_success {
        h.s = 1;
    }
    throw "E";
}

sub t_destructor() {
    hash<auto!> h = {"o": new O("el")};
    on_error {
        h.o = 1;
        printf("after\n");
    }
    throw "E";
}

sub t_destructor_list() {
    list<auto!> l = (new O("el"),);
    on_error {
        l[0] = 1;
        printf("after\n");
    }
    throw "E";
}

sub t_whole_assign() {
    hash<auto> h;
    on_error {
        h = {"a": 1};
        h.x = 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_read_only() {
    hash<auto> h = {"a": 1};
    on_error {
        printf("%y %y\n", h.a, h);
    }
    throw "E";
}

sub t_string_index() {
    hash<auto> h;
    string k = "a";
    on_error {
        h."b c" = 1;
        h{k + "1"} = 2;
        h.(k + "2") = 3;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_map_in_handler() {
    hash<auto> h;
    on_error {
        map h{$1} = $1, (1, 2);
        printf("%y\n", h);
    }
    throw "E";
}

sub t_error_arg() {
    hash<auto> h;
    on_error {
        h.x = $1.err;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_regex_subst() {
    hash<auto> h = {"x": "abc"};
    on_error {
        h.x =~ s/b/z/;
        trim h.x;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_null_coalesce() {
    hash<auto> h;
    on_error {
        h.x = h.y ?? 1;
        printf("%y\n", h);
    }
    throw "E";
}

sub t_exit_with_error_handler() {
    hash<auto> h;
    on_exit {
        h.x = 1;
        printf("%y\n", h);
    }
    on_error {
        printf("not run\n");
    }
}

sub t_success_with_error_handler() {
    hash<auto> h;
    on_success {
        h.x = 1;
        printf("%y\n", h);
    }
    on_exit {
        h.y = 1;
    }
    on_error {
        h.z = 1;
    }
}

sub t_exit_two_ways(bool b) {
    hash<auto> h;
    {
        on_exit {
            h.x = 1;
            printf("%y\n", h);
        }
        if (b) {
            throw "E";
        }
    }
    printf("%y\n", h);
}

sub t_exit_throws_in_handler() {
    hash<auto> h;
    on_exit {
        on_error {
            h.y = 1;
            printf("in %y\n", h);
        }
        h.x = 1;
        throw "G";
    }
}

sub t_exit_list_in_nested_handler() {
    list<auto> l;
    on_exit {
        on_error {
            l[1] = 1;
            printf("in %y\n", l);
        }
        throw "G";
    }
}

sub t_exit_own_local() {
    hash<auto> h;
    on_exit {
        hash<auto> own;
        on_error {
            own.a = 1;
            h.y = own;
            printf("in %y\n", h);
        }
        throw "G";
    }
}

sub t_exit_on_thread_exit(Queue q) {
    hash<auto> h;
    on_exit {
        h.x = 1;
        q.push(h);
    }
    thread_exit;
}

sub t_element_holds_reference() {
    int i = 1;
    hash<auto> h = {"r": \i};
    on_error {
        h.r = 9;
        printf("%y\n", i);
    }
    throw "E";
}

sub t_reference_to_local() {
    int i = 1;
    auto v;
    on_error {
        v = \i;
        v = 5;
        printf("%y %y\n", i, v);
    }
    throw "E";
}

sub t_reference_kept() {
    int i = 1;
    auto v;
    try {
        on_error {
            v = \i;
        }
        throw "E";
    } catch () {} printf("%y\n", v);
    i = 7;
    printf("%y\n", v);
}

sub t_reference_element(hash<auto> h) {
    auto v;
    on_error {
        v = h.r;
        v = 6;
    }
    throw "E";
}

sub t_reference_element_kept(hash<auto> h) {
    auto v;
    try {
        on_error {
            v = h.r;
        }
        throw "E";
    } catch () {} h.r = 8;
    printf("%y\n", v);
}

sub t_reference_added(hash<auto> h) {
    auto v;
    on_error {
        v += h.r;
        v = 9;
        printf("%y\n", v);
    }
    throw "E";
}

sub t_reference_in_function(hash<auto> h) {
    auto v = h.r;
    on_error {
        v = 9;
        printf("%y\n", v);
    }
    throw "E";
}

sub t_reference_in_nested_handler(hash<auto> h) {
    auto v;
    try {
        on_error {
            on_error {
                v = h.r;
            }
            throw "F";
        }
        throw "E";
    } catch () {
    }
    v = 5;
    printf("%y\n", v);
}

sub t_foreach_in_handler(list<auto> l) {
    auto v;
    on_error {
        foreach v in (l) {
            v = 9;
        }
    }
    throw "E";
}

sub t_foreach_in_handler_then_assigned(list<auto> l) {
    auto v;
    try {
        on_error {
            foreach v in (l) {
                printf("%y\n", v);
            }
        }
        throw "E";
    } catch () {} v = 5;
    printf("%y\n", v);
}

sub t_foreach_removed(list<auto> l) {
    auto v;
    try {
        on_error {
            foreach v in (l) {
                printf("%y\n", v);
            }
        }
        throw "E";
    } catch () {} auto x = remove v;
    printf("%y %y\n", x, v);
}

sub t_foreach_around_handler(list<auto> l) {
    foreach auto v in (l) {
        on_error {
            v = 9;
            printf("%y\n", v);
        }
        throw "E";
    }
}

sub t_foreach_around_exit(list<auto> l) {
    foreach auto v in (l) {
        on_exit {
            v = 9;
            printf("%y\n", v);
        }
    }
}

sub t_foreach_read_in_handler(list<auto> l) {
    foreach auto v in (l) {
        on_error {
            printf("%y\n", v);
        }
        throw "E";
    }
}

# the same changes in a function without a handler
sub t_function_changes() {
    hash<auto> h;
    h.x = "1";
    printf("%y\n", h);
    hash<auto> d;
    string k = "k";
    d{k} = 2;
    printf("%y\n", d);
    list<auto> l;
    l[1] = 3;
    printf("%y\n", l);
}

hash<string, code> forms = {
    "function_changes": \t_function_changes(),
    "const_key": \t_const_key(),
    "dyn_key": \t_dyn_key(),
    "list_idx": \t_list_idx(),
    "list_filled": \t_list_filled(),
    "list_dyn": \t_list_dyn(),
    "typed_hash": \t_typed_hash(),
    "typed_list": \t_typed_list(),
    "hashdecl": \t_hashdecl(),
    "auto_hash": \t_auto_hash(),
    "auto_list": \t_auto_list(),
    "opt_hash": \t_opt_hash(),
    "any_unset": \t_any_unset(),
    "object": \t_object(),
    "object_member_elem": \t_object_member_elem(),
    "plus_eq": \t_plus_eq(),
    "plus_eq_unset": \t_plus_eq_unset(),
    "plus_eq_dyn": \t_plus_eq_dyn(),
    "plus_eq_list": \t_plus_eq_list(),
    "plus_eq_str": \t_plus_eq_str(),
    "minus_eq": \t_minus_eq(),
    "mul_eq": \t_mul_eq(),
    "whole_plus": \t_whole_plus(),
    "whole_list_plus": \t_whole_list_plus(),
    "incr": \t_incr(),
    "decr_list": \t_decr_list(),
    "delete_key": \t_delete_key(),
    "remove_key": \t_remove_key(),
    "delete_whole": \t_delete_whole(),
    "push": \t_push(),
    "push_elem": \t_push_elem(),
    "unshift_pop": \t_unshift_pop(),
    "splice": \t_splice(),
    "extract": \t_extract(),
    "splice_str": \t_splice_str(),
    "binary": \t_binary(),
    "binary_splice": \t_binary_splice(),
    "string_plus": \t_string_plus(),
    "int_plus": \t_int_plus(),
    "ref_elem": \t_ref_elem(),
    "ref_elem_unset": \t_ref_elem_unset(),
    "ref_foreach": \t_ref_foreach(),
    "foreach_var": \t_foreach_var(),
    "multi_assign": \t_multi_assign(),
    "assign_expr": \t_assign_expr(),
    "self_nest": \t_self_nest(),
    "alias": \t_alias(),
    "slice": \t_slice(),
    "nested_key": \t_nested_key(),
    "nested_block": \t_nested_block(),
    "nested_handler": \t_nested_handler(),
    "nested_exit": \t_nested_exit(),
    "two_handlers": \t_two_handlers(),
    "exit_reads": \t_exit_reads(),
    "if_in_handler": \t_if_in_handler(),
    "loop_in_handler": \t_loop_in_handler(),
    "try_in_handler": \t_try_in_handler(),
    "in_loop": \t_in_loop(),
    "loop_local": \t_loop_local(),
    "caught": \t_caught(),
    "caught_after": \t_caught_after(),
    "return_in_handler": \t_return_in_handler(),
    "rethrow": \t_rethrow(),
    "throw_in_handler": \t_throw_in_handler(),
    "closure_bound": \t_closure_bound(),
    "closure_in_handler": \t_closure_in_handler(),
    "param": \t_param(),
    "method": \t_method(),
    "static_method": \t_static_method(),
    "exit_exc": \t_exit_exc(),
    "exit_norm": \t_exit_norm(),
    "success": \t_success(),
    "error_and_exit": \t_error_and_exit(),
    "destructor": \t_destructor(),
    "destructor_list": \t_destructor_list(),
    "whole_assign": \t_whole_assign(),
    "read_only": \t_read_only(),
    "string_index": \t_string_index(),
    "map_in_handler": \t_map_in_handler(),
    "error_arg": \t_error_arg(),
    "regex_subst": \t_regex_subst(),
    "null_coalesce": \t_null_coalesce(),
    "exit_with_error_handler": \t_exit_with_error_handler(),
    "success_with_error_handler": \t_success_with_error_handler(),
    "exit_two_ways": sub () {
        t_exit_two_ways(False);
        t_exit_two_ways(True);
    },
    "exit_throws_in_handler": \t_exit_throws_in_handler(),
    "exit_list_in_nested_handler": \t_exit_list_in_nested_handler(),
    "exit_own_local": \t_exit_own_local(),
    "exit_on_thread_exit": sub () {
        Queue q();
        background t_exit_on_thread_exit(q);
        printf("%y\n", q.get());
    },
    "element_holds_reference": \t_element_holds_reference(),
    "reference_to_local": \t_reference_to_local(),
    "reference_kept": \t_reference_kept(),
    "reference_element": sub () {
        int a = 1;
        hash<auto> h = {"r": \a};
        try {
            t_reference_element(h);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "reference_element_kept": sub () {
        int a = 1;
        hash<auto> h = {"r": \a};
        try {
            t_reference_element_kept(h);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "reference_added": sub () {
        int a = 1;
        hash<auto> h = {"r": \a};
        try {
            t_reference_added(h);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "reference_in_function": sub () {
        int a = 1;
        hash<auto> h = {"r": \a};
        try {
            t_reference_in_function(h);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "reference_in_nested_handler": sub () {
        int a = 1;
        hash<auto> h = {"r": \a};
        t_reference_in_nested_handler(h);
        printf("after %y\n", a);
    },
    "foreach_in_handler": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_in_handler(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "foreach_in_handler_then_assigned": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_in_handler_then_assigned(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "foreach_removed": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_removed(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "foreach_around_handler": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_around_handler(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "foreach_around_exit": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_around_exit(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
    "foreach_read_in_handler": sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            t_foreach_read_in_handler(l);
        } catch () {
        }
        printf("after %y\n", a);
    },
};

# top-level code: the variables of a block and a variable that functions can use
{
    hash<auto> top;
    for (int i = 0; i < 2; ++i) {
        try {
            on_error {
                top.x += 1;
                top.y = i;
                printf("top: %y\n", top);
            }
            throw "E";
        } catch () {
        }
    }
    printf("top: %y\n", top);
}

foreach hash<auto> i in (forms.pairIterator()) {
    # the second call runs what the first one compiled
    for (int j = 0; j < 2; ++j) {
        printf("%s: ", i.key);
        try {
            i.value();
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s %s\n", i.key, ex.err, ex.next ? ex.next.err : "");
        }
    }
}

# closures are compiled when they have been called often enough: the result of a call must not change then
hash<string, code> closures = {
    "hot hash": string sub () {
        hash<auto> h;
        string rv = "?";
        try {
            on_error {
                h.x = "1";
                rv = sprintf("%y", h);
            }
            throw "E";
        } catch () {
        }
        return rv + sprintf(" %y", h);
    },
    "hot list": string sub () {
        list<auto!> l = (1, 2);
        string rv = "?";
        try {
            on_error {
                l[1] = "1";
                rv = sprintf("%y", l);
            }
            throw "E";
        } catch () {
        }
        return rv + sprintf(" %y", l);
    },
    "hot dynamic key": string sub () {
        hash<string, int> h;
        string k = "k";
        string rv = "?";
        try {
            on_error {
                h{k} = 1;
                rv = sprintf("%y", h);
            }
            throw "E";
        } catch () {
        }
        return rv + sprintf(" %y", h);
    },
    "hot exit": string sub () {
        hash<auto> h;
        string rv = "?";
        {
            on_exit {
                h.x = "1";
                rv = sprintf("%y", h);
            }
            on_error {
                rv = "not run";
            }
        }
        return rv + sprintf(" %y", h);
    },
    "hot reference": string sub () {
        int a = 1;
        list<auto> l = (\a,);
        try {
            foreach auto v in (l) {
                on_error {
                    v = 9;
                }
                throw "E";
            }
        } catch () {
        }
        return sprintf("%y", a);
    },
};
foreach hash<auto> i in (closures.pairIterator()) {
    # the results of the calls, each with the number of the first call that gave it
    hash<string, int> results;
    for (int j = 0; j < 300; ++j) {
        string rv = i.value();
        if (!results.hasKey(rv)) {
            results{rv} = j;
        }
    }
    printf("%s: %y\n", i.key, results);
}
