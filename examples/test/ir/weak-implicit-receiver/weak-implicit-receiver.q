#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a method is called on an implicit argument that is a weak reference to an object with one other holder, a global
# variable, which the method can remove; weak-implicit-receiver.qtest runs it in every execution mode, where its output
# must be that of the AST interpreter; the argument is the number of rounds

%modern
%allow-weak-references
%disable-all-warnings

class Item {
    public {
        int n;
        *Item a;
    }

    constructor(int n, *Item a) {
        self.n = n;
        self.a = a;
    }

    destructor() {
        printf("destroyed %d\n", n);
    }

    int get(*auto x) {
        return n;
    }

    int drop(*auto x) {
        remove held;
        print("dropped\n");
        n += 10;
        return n;
    }

    int raise(*auto x) {
        remove held;
        throw "ROW", sprintf("raised %d", n);
    }
}

#! a class of its own that overrides the method
class Sub inherits Item {
    constructor(int n, *Item a) : Item(n, a) {
    }

    int drop(*auto x) {
        print("sub ");
        return Item::drop(x);
    }
}

#! an object whose destructor raises an exception
class Raiser inherits Item {
    constructor(int n, *Item a) : Item(n, a) {
    }

    destructor() {
        throw "DESTROYED", sprintf("raised by the destructor of %d", n);
    }
}

#! an object with a holder of its own in a hash
class Member {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }

    destructor() {
        printf("destroyed member %d\n", n);
    }

    int leave(*auto x) {
        remove holders{n.toString()};
        printf("member %d left\n", n);
        return n;
    }
}

#! the holders of the objects of the rows with several elements
our hash<auto> holders;

#! the only strong holder of the object while a row runs
our *Item held;

list<auto!> sub weak_list(auto first) {
    list<auto!> l = (first,);
    l[1] := held;
    return l;
}

auto sub nothing_auto() {
    return NOTHING;
}

list<auto!> sub weak_first(auto second) {
    list<auto!> l = (second, second);
    l[0] := held;
    return l;
}

sub finish(string row, auto rv) {
    printf("%s back %y\n", row, rv);
    print(held ? "held\n" : "not held\n");
    remove held;
    print("released\n");
}

sub row_map_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.get(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_get", rv);
}

sub row_map_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_drop", rv);
}

sub row_map_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.raise(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_raise", rv);
}

sub row_map_typed_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map cast<Item>($1).get(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_typed_get", rv);
}

sub row_map_typed_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map cast<Item>($1).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_typed_drop", rv);
}

sub row_map_typed_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map cast<Item>($1).raise(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_typed_raise", rv);
}

sub row_map_argument_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.get("text"), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_argument_get", rv);
}

sub row_map_argument_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop("text"), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_argument_drop", rv);
}

sub row_map_argument_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.raise("text"), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_argument_raise", rv);
}

sub row_map_choice_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map ($1 ?? nothing_auto()).get(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_choice_get", rv);
}

sub row_map_choice_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map ($1 ?? nothing_auto()).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_choice_drop", rv);
}

sub row_map_choice_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map ($1 ?? nothing_auto()).raise(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_choice_raise", rv);
}

sub row_map_hash_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map {$1.get(): 1}, l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_hash_get", rv);
}

sub row_map_hash_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map {$1.drop(): 1}, l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_hash_drop", rv);
}

sub row_map_hash_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map {$1.raise(): 1}, l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_hash_raise", rv);
}

sub row_map_member_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.a.get(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_member_get", rv);
}

sub row_map_member_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.a.drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_member_drop", rv);
}

sub row_map_member_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.a.raise(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_member_raise", rv);
}

sub row_select_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = (select l, $1.typeCode() == NT_OBJECT && $1.get() > 1000).size();
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("select_get", rv);
}

sub row_select_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = (select l, $1.typeCode() == NT_OBJECT && $1.drop() > 1000).size();
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("select_drop", rv);
}

sub row_select_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = (select l, $1.typeCode() == NT_OBJECT && $1.raise() > 1000).size();
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("select_raise", rv);
}

sub row_foldl_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldl $1 + $2.get(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_get", rv);
}

sub row_foldl_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldl $1 + $2.drop(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_drop", rv);
}

sub row_foldl_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldl $1 + $2.raise(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_raise", rv);
}

sub row_foldl_first_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> r = weak_first(5);
    auto rv;
    try {
        rv = foldl $1.get() + $2, r;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_first_get", rv);
}

sub row_foldl_first_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> r = weak_first(5);
    auto rv;
    try {
        rv = foldl $1.drop() + $2, r;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_first_drop", rv);
}

sub row_foldl_first_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> r = weak_first(5);
    auto rv;
    try {
        rv = foldl $1.raise() + $2, r;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_first_raise", rv);
}

sub row_foldr_get(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldr $1.get() + $2, l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldr_get", rv);
}

sub row_foldr_drop(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldr $1.drop() + $2, l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldr_drop", rv);
}

sub row_foldr_raise(int id) {
    held = new Item(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldr $1.raise() + $2, l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldr_raise", rv);
}

sub row_map_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_drop_sub", rv);
}

sub row_map_typed_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map cast<Item>($1).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_typed_drop_sub", rv);
}

sub row_map_argument_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop("text"), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_argument_drop_sub", rv);
}

sub row_map_choice_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map ($1 ?? nothing_auto()).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_choice_drop_sub", rv);
}

sub row_map_hash_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map {$1.drop(): 1}, l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_hash_drop_sub", rv);
}

sub row_map_member_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.a.drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("map_member_drop_sub", rv);
}

sub row_select_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = (select l, $1.typeCode() == NT_OBJECT && $1.drop() > 1000).size();
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("select_drop_sub", rv);
}

sub row_foldl_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldl $1 + $2.drop(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_drop_sub", rv);
}

sub row_foldl_first_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> r = weak_first(5);
    auto rv;
    try {
        rv = foldl $1.drop() + $2, r;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldl_first_drop_sub", rv);
}

sub row_foldr_drop_sub(int id) {
    held = new Sub(id, new Item(id + 100));
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldr $1.drop() + $2, l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    finish("foldr_drop_sub", rv);
}

auto sub call_map(list<auto> l) {
    return map $1.drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_no_try", call_map(weak_list(5)));
}

auto sub call_map_typed(list<auto> l) {
    return map cast<Item>($1).drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_typed_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_typed_no_try", call_map_typed(weak_list(5)));
}

auto sub call_map_argument(list<auto> l) {
    return map $1.drop("text"), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_argument_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_argument_no_try", call_map_argument(weak_list(5)));
}

auto sub call_map_choice(list<auto> l) {
    return map ($1 ?? nothing_auto()).drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_choice_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_choice_no_try", call_map_choice(weak_list(5)));
}

auto sub call_map_hash(list<auto> l) {
    return map {$1.drop(): 1}, l, $1.typeCode() == NT_OBJECT;
}

sub row_map_hash_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_hash_no_try", call_map_hash(weak_list(5)));
}

auto sub call_map_member(list<auto> l) {
    return map $1.a.drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_member_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("map_member_no_try", call_map_member(weak_list(5)));
}

auto sub call_select(list<auto> l) {
    return (select l, $1.typeCode() == NT_OBJECT && $1.drop() > 1000).size();
}

sub row_select_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("select_no_try", call_select(weak_list(5)));
}

auto sub call_foldl(list<auto> l) {
    return foldl $1 + $2.drop(), l;
}

sub row_foldl_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("foldl_no_try", call_foldl(weak_list(5)));
}

auto sub call_foldl_first(list<auto> r) {
    return foldl $1.drop() + $2, r;
}

sub row_foldl_first_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("foldl_first_no_try", call_foldl_first(weak_first(5)));
}

auto sub call_foldr(list<auto> l) {
    return foldr $1.drop() + $2, l;
}

sub row_foldr_no_try(int id) {
    held = new Item(id, new Item(id + 100));
    finish("foldr_no_try", call_foldr(weak_list(5)));
}

#! the destructor raises an exception when the call returns
sub row_map_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_destructor_raise", rv);
}

auto sub call_map_destructor_raise(list<auto> l) {
    return map $1.drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_map_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_map_typed_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map cast<Item>($1).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_typed_destructor_raise", rv);
}

auto sub call_map_typed_destructor_raise(list<auto> l) {
    return map cast<Item>($1).drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_typed_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_map_typed_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_typed_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_map_argument_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.drop("text"), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_argument_destructor_raise", rv);
}

auto sub call_map_argument_destructor_raise(list<auto> l) {
    return map $1.drop("text"), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_argument_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_map_argument_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_argument_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_map_choice_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map ($1 ?? nothing_auto()).drop(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_choice_destructor_raise", rv);
}

auto sub call_map_choice_destructor_raise(list<auto> l) {
    return map ($1 ?? nothing_auto()).drop(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_choice_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_map_choice_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_choice_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_map_both_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = map $1.raise(), l, $1.typeCode() == NT_OBJECT;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_both_destructor_raise", rv);
}

auto sub call_map_both_destructor_raise(list<auto> l) {
    return map $1.raise(), l, $1.typeCode() == NT_OBJECT;
}

sub row_map_both_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_map_both_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("map_both_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_select_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = (select l, $1.typeCode() == NT_OBJECT && $1.drop() > 1000).size();
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("select_destructor_raise", rv);
}

auto sub call_select_destructor_raise(list<auto> l) {
    return (select l, $1.typeCode() == NT_OBJECT && $1.drop() > 1000).size();
}

sub row_select_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_select_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("select_destructor_raise_no_try", rv);
}

#! the destructor raises an exception when the call returns
sub row_foldl_destructor_raise(int id) {
    held = new Raiser(id);
    list<auto> l = weak_list(5);
    auto rv;
    try {
        rv = foldl $1 + $2.drop(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("foldl_destructor_raise", rv);
}

auto sub call_foldl_destructor_raise(list<auto> l) {
    return foldl $1 + $2.drop(), l;
}

sub row_foldl_destructor_raise_no_try(int id) {
    held = new Raiser(id);
    auto rv;
    try {
        rv = call_foldl_destructor_raise(weak_list(5));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc + (ex.next ? " after " + ex.next.err : "");
    }
    finish("foldl_destructor_raise_no_try", rv);
}

#! a list with weak references to several objects, each with one other holder
list<auto> sub weak_members(int id) {
    list<auto> l = ();
    for (int n = 0; n < 3; ++n) {
        holders{(id * 10 + n).toString()} = new Member(id * 10 + n);
        l[n] := holders{(id * 10 + n).toString()};
    }
    return l;
}

#! the same call is made for one weak reference after the other
sub row_several(int id) {
    list<auto> l = weak_members(id);
    auto rv;
    try {
        rv = map $1.leave(), l;
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    printf("several back %y, %d holders\n", rv, holders.size());
}

list<auto> sub call_several(list<auto> l) {
    return map $1.leave("text"), l;
}

sub row_several_no_try(int id) {
    list<auto> l = weak_members(id);
    printf("several_no_try back %y, %d holders\n", call_several(l), holders.size());
}

int rounds = ARGV[0].toInt();
for (int i = 1; i <= rounds; ++i) {
    print("row map_get\n");
    row_map_get(i);
    print("row map_drop\n");
    row_map_drop(i);
    print("row map_raise\n");
    row_map_raise(i);
    print("row map_typed_get\n");
    row_map_typed_get(i);
    print("row map_typed_drop\n");
    row_map_typed_drop(i);
    print("row map_typed_raise\n");
    row_map_typed_raise(i);
    print("row map_argument_get\n");
    row_map_argument_get(i);
    print("row map_argument_drop\n");
    row_map_argument_drop(i);
    print("row map_argument_raise\n");
    row_map_argument_raise(i);
    print("row map_choice_get\n");
    row_map_choice_get(i);
    print("row map_choice_drop\n");
    row_map_choice_drop(i);
    print("row map_choice_raise\n");
    row_map_choice_raise(i);
    print("row map_hash_get\n");
    row_map_hash_get(i);
    print("row map_hash_drop\n");
    row_map_hash_drop(i);
    print("row map_hash_raise\n");
    row_map_hash_raise(i);
    print("row map_member_get\n");
    row_map_member_get(i);
    print("row map_member_drop\n");
    row_map_member_drop(i);
    print("row map_member_raise\n");
    row_map_member_raise(i);
    print("row select_get\n");
    row_select_get(i);
    print("row select_drop\n");
    row_select_drop(i);
    print("row select_raise\n");
    row_select_raise(i);
    print("row foldl_get\n");
    row_foldl_get(i);
    print("row foldl_drop\n");
    row_foldl_drop(i);
    print("row foldl_raise\n");
    row_foldl_raise(i);
    print("row foldl_first_get\n");
    row_foldl_first_get(i);
    print("row foldl_first_drop\n");
    row_foldl_first_drop(i);
    print("row foldl_first_raise\n");
    row_foldl_first_raise(i);
    print("row foldr_get\n");
    row_foldr_get(i);
    print("row foldr_drop\n");
    row_foldr_drop(i);
    print("row foldr_raise\n");
    row_foldr_raise(i);
    print("row map_drop_sub\n");
    row_map_drop_sub(i);
    print("row map_typed_drop_sub\n");
    row_map_typed_drop_sub(i);
    print("row map_argument_drop_sub\n");
    row_map_argument_drop_sub(i);
    print("row map_choice_drop_sub\n");
    row_map_choice_drop_sub(i);
    print("row map_hash_drop_sub\n");
    row_map_hash_drop_sub(i);
    print("row map_member_drop_sub\n");
    row_map_member_drop_sub(i);
    print("row select_drop_sub\n");
    row_select_drop_sub(i);
    print("row foldl_drop_sub\n");
    row_foldl_drop_sub(i);
    print("row foldl_first_drop_sub\n");
    row_foldl_first_drop_sub(i);
    print("row foldr_drop_sub\n");
    row_foldr_drop_sub(i);
    print("row map_no_try\n");
    row_map_no_try(i);
    print("row map_typed_no_try\n");
    row_map_typed_no_try(i);
    print("row map_argument_no_try\n");
    row_map_argument_no_try(i);
    print("row map_choice_no_try\n");
    row_map_choice_no_try(i);
    print("row map_hash_no_try\n");
    row_map_hash_no_try(i);
    print("row map_member_no_try\n");
    row_map_member_no_try(i);
    print("row select_no_try\n");
    row_select_no_try(i);
    print("row foldl_no_try\n");
    row_foldl_no_try(i);
    print("row foldl_first_no_try\n");
    row_foldl_first_no_try(i);
    print("row foldr_no_try\n");
    row_foldr_no_try(i);
    print("row map_destructor_raise\n");
    row_map_destructor_raise(i);
    print("row map_destructor_raise_no_try\n");
    row_map_destructor_raise_no_try(i);
    print("row map_typed_destructor_raise\n");
    row_map_typed_destructor_raise(i);
    print("row map_typed_destructor_raise_no_try\n");
    row_map_typed_destructor_raise_no_try(i);
    print("row map_argument_destructor_raise\n");
    row_map_argument_destructor_raise(i);
    print("row map_argument_destructor_raise_no_try\n");
    row_map_argument_destructor_raise_no_try(i);
    print("row map_choice_destructor_raise\n");
    row_map_choice_destructor_raise(i);
    print("row map_choice_destructor_raise_no_try\n");
    row_map_choice_destructor_raise_no_try(i);
    print("row map_both_destructor_raise\n");
    row_map_both_destructor_raise(i);
    print("row map_both_destructor_raise_no_try\n");
    row_map_both_destructor_raise_no_try(i);
    print("row select_destructor_raise\n");
    row_select_destructor_raise(i);
    print("row select_destructor_raise_no_try\n");
    row_select_destructor_raise_no_try(i);
    print("row foldl_destructor_raise\n");
    row_foldl_destructor_raise(i);
    print("row foldl_destructor_raise_no_try\n");
    row_foldl_destructor_raise_no_try(i);
    print("row several\n");
    row_several(i);
    print("row several_no_try\n");
    row_several_no_try(i);
}
