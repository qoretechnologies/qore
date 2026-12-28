# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# makes hash and list literals with elements that have no value, although the operator that gives them has the type of
# its operand: select over a single value that its condition does not accept, and foldl and foldr over an empty list;
# prints the type and value of each, which literal-element-no-value.qtest checks
%modern

auto sub same(auto v) {
    return v;
}

auto sub hash_first_int(int v, bool ok) {
    return {"a": (select v, ok), "b": 3};
}

auto sub hash_last_int(int v, bool ok) {
    return {"a": 3, "b": (select v, ok)};
}

auto sub hash_one_int(int v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_int(int v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": 3};
    return h;
}

auto sub hash_optional_int(int v, bool ok) {
    hash<string, *int> h = {"a": (select v, ok), "b": 3};
    return h;
}

auto sub hash_arg_int(int v, bool ok) {
    return same({"a": (select v, ok), "b": 3});
}

auto sub hash_nested_int(int v, bool ok) {
    return {"h": {"a": (select v, ok), "b": 3}};
}

auto sub list_first_int(int v, bool ok) {
    return ((select v, ok), 3);
}

auto sub list_last_int(int v, bool ok) {
    return (3, (select v, ok));
}

auto sub list_optional_int(int v, bool ok) {
    list<*int> l = ((select v, ok), 3);
    return l;
}

auto sub hash_first_float(float v, bool ok) {
    return {"a": (select v, ok), "b": 2.5};
}

auto sub hash_last_float(float v, bool ok) {
    return {"a": 2.5, "b": (select v, ok)};
}

auto sub hash_one_float(float v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_float(float v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": 2.5};
    return h;
}

auto sub hash_optional_float(float v, bool ok) {
    hash<string, *float> h = {"a": (select v, ok), "b": 2.5};
    return h;
}

auto sub hash_arg_float(float v, bool ok) {
    return same({"a": (select v, ok), "b": 2.5});
}

auto sub hash_nested_float(float v, bool ok) {
    return {"h": {"a": (select v, ok), "b": 2.5}};
}

auto sub list_first_float(float v, bool ok) {
    return ((select v, ok), 2.5);
}

auto sub list_last_float(float v, bool ok) {
    return (2.5, (select v, ok));
}

auto sub list_optional_float(float v, bool ok) {
    list<*float> l = ((select v, ok), 2.5);
    return l;
}

auto sub hash_first_bool(bool v, bool ok) {
    return {"a": (select v, ok), "b": True};
}

auto sub hash_last_bool(bool v, bool ok) {
    return {"a": True, "b": (select v, ok)};
}

auto sub hash_one_bool(bool v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_bool(bool v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": True};
    return h;
}

auto sub hash_optional_bool(bool v, bool ok) {
    hash<string, *bool> h = {"a": (select v, ok), "b": True};
    return h;
}

auto sub hash_arg_bool(bool v, bool ok) {
    return same({"a": (select v, ok), "b": True});
}

auto sub hash_nested_bool(bool v, bool ok) {
    return {"h": {"a": (select v, ok), "b": True}};
}

auto sub list_first_bool(bool v, bool ok) {
    return ((select v, ok), True);
}

auto sub list_last_bool(bool v, bool ok) {
    return (True, (select v, ok));
}

auto sub list_optional_bool(bool v, bool ok) {
    list<*bool> l = ((select v, ok), True);
    return l;
}

auto sub hash_first_number(number v, bool ok) {
    return {"a": (select v, ok), "b": 3n};
}

auto sub hash_last_number(number v, bool ok) {
    return {"a": 3n, "b": (select v, ok)};
}

auto sub hash_one_number(number v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_number(number v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": 3n};
    return h;
}

auto sub hash_optional_number(number v, bool ok) {
    hash<string, *number> h = {"a": (select v, ok), "b": 3n};
    return h;
}

auto sub hash_arg_number(number v, bool ok) {
    return same({"a": (select v, ok), "b": 3n});
}

auto sub hash_nested_number(number v, bool ok) {
    return {"h": {"a": (select v, ok), "b": 3n}};
}

auto sub list_first_number(number v, bool ok) {
    return ((select v, ok), 3n);
}

auto sub list_last_number(number v, bool ok) {
    return (3n, (select v, ok));
}

auto sub list_optional_number(number v, bool ok) {
    list<*number> l = ((select v, ok), 3n);
    return l;
}

auto sub hash_first_string(string v, bool ok) {
    return {"a": (select v, ok), "b": "w"};
}

auto sub hash_last_string(string v, bool ok) {
    return {"a": "w", "b": (select v, ok)};
}

auto sub hash_one_string(string v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_string(string v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": "w"};
    return h;
}

auto sub hash_optional_string(string v, bool ok) {
    hash<string, *string> h = {"a": (select v, ok), "b": "w"};
    return h;
}

auto sub hash_arg_string(string v, bool ok) {
    return same({"a": (select v, ok), "b": "w"});
}

auto sub hash_nested_string(string v, bool ok) {
    return {"h": {"a": (select v, ok), "b": "w"}};
}

auto sub list_first_string(string v, bool ok) {
    return ((select v, ok), "w");
}

auto sub list_last_string(string v, bool ok) {
    return ("w", (select v, ok));
}

auto sub list_optional_string(string v, bool ok) {
    list<*string> l = ((select v, ok), "w");
    return l;
}

auto sub hash_first_binary(binary v, bool ok) {
    return {"a": (select v, ok), "b": <03>};
}

auto sub hash_last_binary(binary v, bool ok) {
    return {"a": <03>, "b": (select v, ok)};
}

auto sub hash_one_binary(binary v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_binary(binary v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": <03>};
    return h;
}

auto sub hash_optional_binary(binary v, bool ok) {
    hash<string, *binary> h = {"a": (select v, ok), "b": <03>};
    return h;
}

auto sub hash_arg_binary(binary v, bool ok) {
    return same({"a": (select v, ok), "b": <03>});
}

auto sub hash_nested_binary(binary v, bool ok) {
    return {"h": {"a": (select v, ok), "b": <03>}};
}

auto sub list_first_binary(binary v, bool ok) {
    return ((select v, ok), <03>);
}

auto sub list_last_binary(binary v, bool ok) {
    return (<03>, (select v, ok));
}

auto sub list_optional_binary(binary v, bool ok) {
    list<*binary> l = ((select v, ok), <03>);
    return l;
}

auto sub hash_first_date(date v, bool ok) {
    return {"a": (select v, ok), "b": 3D};
}

auto sub hash_last_date(date v, bool ok) {
    return {"a": 3D, "b": (select v, ok)};
}

auto sub hash_one_date(date v, bool ok) {
    return {"a": (select v, ok)};
}

auto sub hash_auto_date(date v, bool ok) {
    hash<auto> h = {"a": (select v, ok), "b": 3D};
    return h;
}

auto sub hash_optional_date(date v, bool ok) {
    hash<string, *date> h = {"a": (select v, ok), "b": 3D};
    return h;
}

auto sub hash_arg_date(date v, bool ok) {
    return same({"a": (select v, ok), "b": 3D});
}

auto sub hash_nested_date(date v, bool ok) {
    return {"h": {"a": (select v, ok), "b": 3D}};
}

auto sub list_first_date(date v, bool ok) {
    return ((select v, ok), 3D);
}

auto sub list_last_date(date v, bool ok) {
    return (3D, (select v, ok));
}

auto sub list_optional_date(date v, bool ok) {
    list<*date> l = ((select v, ok), 3D);
    return l;
}

auto sub foldl_hash_int(list<int> l) {
    return {"a": (foldl $1 + $2, l), "b": 3};
}

auto sub foldl_list_int(list<int> l) {
    return ((foldl $1 + $2, l), 3);
}

auto sub foldl_hash_float(list<float> l) {
    return {"a": (foldl $1 + $2, l), "b": 2.5};
}

auto sub foldl_list_float(list<float> l) {
    return ((foldl $1 + $2, l), 2.5);
}

auto sub foldl_hash_string(list<string> l) {
    return {"a": (foldl $1 + $2, l), "b": "w"};
}

auto sub foldl_list_string(list<string> l) {
    return ((foldl $1 + $2, l), "w");
}

auto sub foldr_hash_int(list<int> l) {
    return {"a": (foldr $1 + $2, l), "b": 3};
}

auto sub foldr_list_int(list<int> l) {
    return ((foldr $1 + $2, l), 3);
}

auto sub foldr_hash_float(list<float> l) {
    return {"a": (foldr $1 + $2, l), "b": 2.5};
}

auto sub foldr_list_float(list<float> l) {
    return ((foldr $1 + $2, l), 2.5);
}

auto sub foldr_hash_string(list<string> l) {
    return {"a": (foldr $1 + $2, l), "b": "w"};
}

auto sub foldr_list_string(list<string> l) {
    return ((foldr $1 + $2, l), "w");
}

auto sub conditional_int(int v, bool ok, bool n) {
    return ((n ? v : (select v, ok)), 3);
}

# the value type of the hash is the type of the operator, also if the value has a more specific type
class Base {
    public {
        int a;
    }

    constructor(int a) {
        self.a = a;
    }
}

class Derived inherits Base {
    constructor(int a) : Base(a) {
    }
}

Base sub pick(Base x, Base y) {
    return x.a > y.a ? x : y;
}

auto sub wider_foldl_call() {
    list<Base> l = (new Derived(1), new Derived(2));
    auto h = {"a": (foldl pick($1, $2), l)};
    string type = h.fullType();
    h.b = new Base(9);
    return {"type": type, "sum": h.a.a + h.b.a};
}

auto sub wider_foldr_call() {
    list<Base> l = (new Derived(1), new Derived(2));
    auto h = {"a": (foldr pick($1, $2), l), "c": new Base(3)};
    string type = h.fullType();
    h.b = new Base(9);
    return {"type": type, "sum": h.a.a + h.b.a + h.c.a};
}

auto sub wider_foldl_conditional() {
    list<Base> l = (new Derived(1), new Derived(2));
    auto h = {"a": (foldl $1.a > $2.a ? $1 : $2, l)};
    string type = h.fullType();
    h.b = new Base(9);
    return {"type": type, "sum": h.a.a + h.b.a};
}

auto sub wider_foldl_hash() {
    list<hash<auto>> l = ({"x": 1}, {"y": 2});
    auto h = {"a": (foldl $1 + $2, l)};
    string type = h.fullType();
    h.b = {"q": "r"};
    return {"type": type, "hash": h};
}

auto sub wider_foldl_union() {
    list<union<int, string>> l = (1, 2);
    auto h = {"a": (foldl $1 > $2 ? $1 : $2, l)};
    string type = h.fullType();
    h.b = "text";
    return {"type": type, "hash": h};
}

# an operator that always gives a value keeps its type: a fold of a single value, and select over a list or an iterator
auto sub always_foldl_single(int v) {
    return {"a": (foldl $1 + $2, v)};
}

auto sub always_foldr_single(int v) {
    return {"a": (foldr $1 + $2, v)};
}

auto sub always_select_list(list<int> l) {
    return {"a": (select l, $1 > 1)};
}

auto sub always_select_iterator(ListIterator i) {
    return {"a": (select i, $1 > 1)};
}

# the variant for the type of the literal: the one that accepts a missing value if an element is a fold
string sub variant_of(hash<string, int> h) {
    return "int";
}

string sub variant_of(hash<string, *int> h) {
    return "*int";
}

string sub overload_foldl(list<int> l) {
    return variant_of({"a": (foldl $1 + $2, l)});
}

string sub overload_foldr(list<int> l) {
    return variant_of({"a": (foldr $1 + $2, l)});
}

string sub overload_plain(int i) {
    return variant_of({"a": i});
}

# operators with a fold as operand: ?: gives the value of a fold, and +, - and * give no value for two operands without
# a value; the type found by the parser for the operand does not show that it can have none

auto sub operand_hash_cond_right(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? v : (foldl $1 + $2, l), "b": 3};
}

auto sub operand_list_cond_right(list<int> l, int v, *int q, bool ok) {
    return (ok ? v : (foldl $1 + $2, l), 3);
}

auto sub operand_hash_cond_left(list<int> l, int v, *int q, bool ok) {
    return {"a": !ok ? (foldl $1 + $2, l) : 7, "b": 3};
}

auto sub operand_list_cond_left(list<int> l, int v, *int q, bool ok) {
    return (!ok ? (foldl $1 + $2, l) : 7, 3);
}

auto sub operand_hash_cond_foldr(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? 7 : (foldr $1 + $2, l), "b": 3};
}

auto sub operand_list_cond_foldr(list<int> l, int v, *int q, bool ok) {
    return (ok ? 7 : (foldr $1 + $2, l), 3);
}

auto sub operand_hash_cond_both(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? (foldl $1 + $2, l) : (foldr $1 + $2, l), "b": 3};
}

auto sub operand_list_cond_both(list<int> l, int v, *int q, bool ok) {
    return (ok ? (foldl $1 + $2, l) : (foldr $1 + $2, l), 3);
}

auto sub operand_hash_cond_nested(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? 1 : (v ? (foldl $1 + $2, l) : 2), "b": 3};
}

auto sub operand_list_cond_nested(list<int> l, int v, *int q, bool ok) {
    return (ok ? 1 : (v ? (foldl $1 + $2, l) : 2), 3);
}

auto sub operand_hash_sum(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + (foldr $1 + $2, l), "b": 3};
}

auto sub operand_list_sum(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + (foldr $1 + $2, l), 3);
}

auto sub operand_hash_sum_three(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + (foldl $1 + $2, l) + (foldr $1 + $2, l), "b": 3};
}

auto sub operand_list_sum_three(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + (foldl $1 + $2, l) + (foldr $1 + $2, l), 3);
}

auto sub operand_hash_difference(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) - (foldl $1 + $2, l), "b": 3};
}

auto sub operand_list_difference(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) - (foldl $1 + $2, l), 3);
}

auto sub operand_hash_product(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) * (foldl $1 + $2, l), "b": 3};
}

auto sub operand_list_product(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) * (foldl $1 + $2, l), 3);
}

auto sub operand_hash_sum_cond(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + (ok ? 1 : (foldl $1 + $2, l)), "b": 3};
}

auto sub operand_list_sum_cond(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + (ok ? 1 : (foldl $1 + $2, l)), 3);
}

auto sub operand_hash_cond_sum(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? 1 : ((foldl $1 + $2, l) + (foldl $1 + $2, l)), "b": 3};
}

auto sub operand_list_cond_sum(list<int> l, int v, *int q, bool ok) {
    return (ok ? 1 : ((foldl $1 + $2, l) + (foldl $1 + $2, l)), 3);
}

auto sub operand_hash_sum_optional(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + q, "b": 3};
}

auto sub operand_list_sum_optional(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + q, 3);
}

auto sub operand_hash_optional_sum(list<int> l, int v, *int q, bool ok) {
    return {"a": q + (foldl $1 + $2, l), "b": 3};
}

auto sub operand_list_optional_sum(list<int> l, int v, *int q, bool ok) {
    return (q + (foldl $1 + $2, l), 3);
}

auto sub operand_hash_difference_optional(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) - q, "b": 3};
}

auto sub operand_list_difference_optional(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) - q, 3);
}

auto sub operand_hash_product_optional(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) * q, "b": 3};
}

auto sub operand_list_product_optional(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) * q, 3);
}

auto sub operand_hash_sum_select(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + (select v, ok), "b": 3};
}

auto sub operand_list_sum_select(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + (select v, ok), 3);
}

auto sub operand_hash_select_sum(list<int> l, int v, *int q, bool ok) {
    return {"a": (select v, ok) + (foldl $1 + $2, l), "b": 3};
}

auto sub operand_list_select_sum(list<int> l, int v, *int q, bool ok) {
    return ((select v, ok) + (foldl $1 + $2, l), 3);
}

auto sub operand_hash_sum_one(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + 1, "b": 3};
}

auto sub operand_list_sum_one(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + 1, 3);
}

auto sub operand_hash_sum_variable(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) + v, "b": 3};
}

auto sub operand_list_sum_variable(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) + v, 3);
}

auto sub operand_hash_quotient(list<int> l, int v, *int q, bool ok) {
    return {"a": (foldl $1 + $2, l) / 2, "b": 3};
}

auto sub operand_list_quotient(list<int> l, int v, *int q, bool ok) {
    return ((foldl $1 + $2, l) / 2, 3);
}

auto sub operand_hash_cond_variable(list<int> l, int v, *int q, bool ok) {
    return {"a": ok ? v : 7, "b": 3};
}

auto sub operand_list_cond_variable(list<int> l, int v, *int q, bool ok) {
    return (ok ? v : 7, 3);
}

auto sub operand_hash_sum_variables(list<int> l, int v, *int q, bool ok) {
    return {"a": v + v, "b": 3};
}

auto sub operand_list_sum_variables(list<int> l, int v, *int q, bool ok) {
    return (v + v, 3);
}

# the literal is accepted for a type that takes no element without a value, if it has none
hash<string, int> sub operand_typed_sum_variable(list<int> l, int v) {
    hash<string, int> h = {"a": (foldl $1 + $2, l) + v, "b": 3};
    return h;
}

# the other operand can have no value although its type is int: an element of a list, a member of an object, a hash or a
# hashdecl, a static or global variable and a local variable that is not assigned
hashdecl OperandHash {
    int m;
}

class OperandClass {
    public {
        int m;
        static int s;
    }

    setMember(int v) {
        m = v;
    }
}

our int operand_global;

auto sub unset_hash_sum_element(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + l[0], "b": 3};
}

auto sub unset_list_sum_element(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + l[0], 3);
}

auto sub unset_hash_left_element(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": l[0] + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + o.m, "b": 3};
}

auto sub unset_list_sum_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + o.m, 3);
}

auto sub unset_hash_difference_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) - o.m, "b": 3};
}

auto sub unset_list_difference_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) - o.m, 3);
}

auto sub unset_hash_product_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) * o.m, "b": 3};
}

auto sub unset_list_product_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) * o.m, 3);
}

auto sub unset_hash_left_member(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": o.m + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_static(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + OperandClass::s, "b": 3};
}

auto sub unset_list_sum_static(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + OperandClass::s, 3);
}

auto sub unset_hash_left_static(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": OperandClass::s + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_global(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + operand_global, "b": 3};
}

auto sub unset_list_sum_global(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + operand_global, 3);
}

auto sub unset_hash_left_global(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": operand_global + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return {"a": (foldl $1 + $2, l) + i, "b": 3};
}

auto sub unset_list_sum_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return ((foldl $1 + $2, l) + i, 3);
}

auto sub unset_hash_difference_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return {"a": (foldl $1 + $2, l) - i, "b": 3};
}

auto sub unset_list_difference_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return ((foldl $1 + $2, l) - i, 3);
}

auto sub unset_hash_product_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return {"a": (foldl $1 + $2, l) * i, "b": 3};
}

auto sub unset_list_product_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return ((foldl $1 + $2, l) * i, 3);
}

auto sub unset_hash_left_local(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    int i;
    if (ok) {
        i = 4;
    }
    return {"a": i + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_hashdecl(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + h.m, "b": 3};
}

auto sub unset_list_sum_hashdecl(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + h.m, 3);
}

auto sub unset_hash_left_hashdecl(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": h.m + (foldl $1 + $2, l), "b": 3};
}

auto sub unset_hash_sum_key(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": (foldl $1 + $2, l) + k.m, "b": 3};
}

auto sub unset_list_sum_key(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return ((foldl $1 + $2, l) + k.m, 3);
}

auto sub unset_hash_left_key(list<int> l, OperandClass o, hash<OperandHash> h, hash<string, int> k, bool ok) {
    return {"a": k.m + (foldl $1 + $2, l), "b": 3};
}

auto sub operand_float_cond(list<float> l, bool ok) {
    return {"a": ok ? 2.5 : (foldl $1 + $2, l), "b": 2.5};
}

auto sub operand_float_sum(list<float> l, bool ok) {
    return {"a": (foldl $1 + $2, l) + (foldr $1 + $2, l), "b": 2.5};
}

string sub overload_cond(list<int> l, bool ok) {
    return variant_of({"a": ok ? 7 : (foldl $1 + $2, l)});
}

string sub overload_sum(list<int> l, bool ok) {
    return variant_of({"a": (foldl $1 + $2, l) + (foldl $1 + $2, l)});
}

int sub int_only(hash<string, int> h) {
    return h.a;
}

# a function without a variant for a missing value still takes a literal whose elements all have one
int sub overload_int_only(list<int> l) {
    return int_only({"a": (foldl $1 + $2, l)});
}

sub show(string name, auto v) {
    printf("%s: %s %y\n", name, v.fullType(), v);
}

show("hash_first_int", hash_first_int(7, False));
show("hash_first_int", hash_first_int(7, True));
show("hash_last_int", hash_last_int(7, False));
show("hash_last_int", hash_last_int(7, True));
show("hash_one_int", hash_one_int(7, False));
show("hash_one_int", hash_one_int(7, True));
show("hash_auto_int", hash_auto_int(7, False));
show("hash_auto_int", hash_auto_int(7, True));
show("hash_optional_int", hash_optional_int(7, False));
show("hash_optional_int", hash_optional_int(7, True));
show("hash_arg_int", hash_arg_int(7, False));
show("hash_arg_int", hash_arg_int(7, True));
show("hash_nested_int", hash_nested_int(7, False));
show("hash_nested_int", hash_nested_int(7, True));
show("list_first_int", list_first_int(7, False));
show("list_first_int", list_first_int(7, True));
show("list_last_int", list_last_int(7, False));
show("list_last_int", list_last_int(7, True));
show("list_optional_int", list_optional_int(7, False));
show("list_optional_int", list_optional_int(7, True));
show("hash_first_float", hash_first_float(7.5, False));
show("hash_first_float", hash_first_float(7.5, True));
show("hash_last_float", hash_last_float(7.5, False));
show("hash_last_float", hash_last_float(7.5, True));
show("hash_one_float", hash_one_float(7.5, False));
show("hash_one_float", hash_one_float(7.5, True));
show("hash_auto_float", hash_auto_float(7.5, False));
show("hash_auto_float", hash_auto_float(7.5, True));
show("hash_optional_float", hash_optional_float(7.5, False));
show("hash_optional_float", hash_optional_float(7.5, True));
show("hash_arg_float", hash_arg_float(7.5, False));
show("hash_arg_float", hash_arg_float(7.5, True));
show("hash_nested_float", hash_nested_float(7.5, False));
show("hash_nested_float", hash_nested_float(7.5, True));
show("list_first_float", list_first_float(7.5, False));
show("list_first_float", list_first_float(7.5, True));
show("list_last_float", list_last_float(7.5, False));
show("list_last_float", list_last_float(7.5, True));
show("list_optional_float", list_optional_float(7.5, False));
show("list_optional_float", list_optional_float(7.5, True));
show("hash_first_bool", hash_first_bool(True, False));
show("hash_first_bool", hash_first_bool(True, True));
show("hash_last_bool", hash_last_bool(True, False));
show("hash_last_bool", hash_last_bool(True, True));
show("hash_one_bool", hash_one_bool(True, False));
show("hash_one_bool", hash_one_bool(True, True));
show("hash_auto_bool", hash_auto_bool(True, False));
show("hash_auto_bool", hash_auto_bool(True, True));
show("hash_optional_bool", hash_optional_bool(True, False));
show("hash_optional_bool", hash_optional_bool(True, True));
show("hash_arg_bool", hash_arg_bool(True, False));
show("hash_arg_bool", hash_arg_bool(True, True));
show("hash_nested_bool", hash_nested_bool(True, False));
show("hash_nested_bool", hash_nested_bool(True, True));
show("list_first_bool", list_first_bool(True, False));
show("list_first_bool", list_first_bool(True, True));
show("list_last_bool", list_last_bool(True, False));
show("list_last_bool", list_last_bool(True, True));
show("list_optional_bool", list_optional_bool(True, False));
show("list_optional_bool", list_optional_bool(True, True));
show("hash_first_number", hash_first_number(7n, False));
show("hash_first_number", hash_first_number(7n, True));
show("hash_last_number", hash_last_number(7n, False));
show("hash_last_number", hash_last_number(7n, True));
show("hash_one_number", hash_one_number(7n, False));
show("hash_one_number", hash_one_number(7n, True));
show("hash_auto_number", hash_auto_number(7n, False));
show("hash_auto_number", hash_auto_number(7n, True));
show("hash_optional_number", hash_optional_number(7n, False));
show("hash_optional_number", hash_optional_number(7n, True));
show("hash_arg_number", hash_arg_number(7n, False));
show("hash_arg_number", hash_arg_number(7n, True));
show("hash_nested_number", hash_nested_number(7n, False));
show("hash_nested_number", hash_nested_number(7n, True));
show("list_first_number", list_first_number(7n, False));
show("list_first_number", list_first_number(7n, True));
show("list_last_number", list_last_number(7n, False));
show("list_last_number", list_last_number(7n, True));
show("list_optional_number", list_optional_number(7n, False));
show("list_optional_number", list_optional_number(7n, True));
show("hash_first_string", hash_first_string("v", False));
show("hash_first_string", hash_first_string("v", True));
show("hash_last_string", hash_last_string("v", False));
show("hash_last_string", hash_last_string("v", True));
show("hash_one_string", hash_one_string("v", False));
show("hash_one_string", hash_one_string("v", True));
show("hash_auto_string", hash_auto_string("v", False));
show("hash_auto_string", hash_auto_string("v", True));
show("hash_optional_string", hash_optional_string("v", False));
show("hash_optional_string", hash_optional_string("v", True));
show("hash_arg_string", hash_arg_string("v", False));
show("hash_arg_string", hash_arg_string("v", True));
show("hash_nested_string", hash_nested_string("v", False));
show("hash_nested_string", hash_nested_string("v", True));
show("list_first_string", list_first_string("v", False));
show("list_first_string", list_first_string("v", True));
show("list_last_string", list_last_string("v", False));
show("list_last_string", list_last_string("v", True));
show("list_optional_string", list_optional_string("v", False));
show("list_optional_string", list_optional_string("v", True));
show("hash_first_binary", hash_first_binary(<07>, False));
show("hash_first_binary", hash_first_binary(<07>, True));
show("hash_last_binary", hash_last_binary(<07>, False));
show("hash_last_binary", hash_last_binary(<07>, True));
show("hash_one_binary", hash_one_binary(<07>, False));
show("hash_one_binary", hash_one_binary(<07>, True));
show("hash_auto_binary", hash_auto_binary(<07>, False));
show("hash_auto_binary", hash_auto_binary(<07>, True));
show("hash_optional_binary", hash_optional_binary(<07>, False));
show("hash_optional_binary", hash_optional_binary(<07>, True));
show("hash_arg_binary", hash_arg_binary(<07>, False));
show("hash_arg_binary", hash_arg_binary(<07>, True));
show("hash_nested_binary", hash_nested_binary(<07>, False));
show("hash_nested_binary", hash_nested_binary(<07>, True));
show("list_first_binary", list_first_binary(<07>, False));
show("list_first_binary", list_first_binary(<07>, True));
show("list_last_binary", list_last_binary(<07>, False));
show("list_last_binary", list_last_binary(<07>, True));
show("list_optional_binary", list_optional_binary(<07>, False));
show("list_optional_binary", list_optional_binary(<07>, True));
show("hash_first_date", hash_first_date(2D, False));
show("hash_first_date", hash_first_date(2D, True));
show("hash_last_date", hash_last_date(2D, False));
show("hash_last_date", hash_last_date(2D, True));
show("hash_one_date", hash_one_date(2D, False));
show("hash_one_date", hash_one_date(2D, True));
show("hash_auto_date", hash_auto_date(2D, False));
show("hash_auto_date", hash_auto_date(2D, True));
show("hash_optional_date", hash_optional_date(2D, False));
show("hash_optional_date", hash_optional_date(2D, True));
show("hash_arg_date", hash_arg_date(2D, False));
show("hash_arg_date", hash_arg_date(2D, True));
show("hash_nested_date", hash_nested_date(2D, False));
show("hash_nested_date", hash_nested_date(2D, True));
show("list_first_date", list_first_date(2D, False));
show("list_first_date", list_first_date(2D, True));
show("list_last_date", list_last_date(2D, False));
show("list_last_date", list_last_date(2D, True));
show("list_optional_date", list_optional_date(2D, False));
show("list_optional_date", list_optional_date(2D, True));
show("foldl_hash_int", foldl_hash_int(cast<list<int>>(())));
show("foldl_hash_int", foldl_hash_int((1, 2)));
show("foldl_list_int", foldl_list_int(cast<list<int>>(())));
show("foldl_list_int", foldl_list_int((1, 2)));
show("foldl_hash_float", foldl_hash_float(cast<list<float>>(())));
show("foldl_hash_float", foldl_hash_float((1.5, 2.0)));
show("foldl_list_float", foldl_list_float(cast<list<float>>(())));
show("foldl_list_float", foldl_list_float((1.5, 2.0)));
show("foldl_hash_string", foldl_hash_string(cast<list<string>>(())));
show("foldl_hash_string", foldl_hash_string(("a", "b")));
show("foldl_list_string", foldl_list_string(cast<list<string>>(())));
show("foldl_list_string", foldl_list_string(("a", "b")));
show("foldr_hash_int", foldr_hash_int(cast<list<int>>(())));
show("foldr_hash_int", foldr_hash_int((1, 2)));
show("foldr_list_int", foldr_list_int(cast<list<int>>(())));
show("foldr_list_int", foldr_list_int((1, 2)));
show("foldr_hash_float", foldr_hash_float(cast<list<float>>(())));
show("foldr_hash_float", foldr_hash_float((1.5, 2.0)));
show("foldr_list_float", foldr_list_float(cast<list<float>>(())));
show("foldr_list_float", foldr_list_float((1.5, 2.0)));
show("foldr_hash_string", foldr_hash_string(cast<list<string>>(())));
show("foldr_hash_string", foldr_hash_string(("a", "b")));
show("foldr_list_string", foldr_list_string(cast<list<string>>(())));
show("foldr_list_string", foldr_list_string(("a", "b")));
show("conditional_int", conditional_int(7, False, False));
show("conditional_int", conditional_int(7, True, False));
foreach string name in ("wider_foldl_call", "wider_foldr_call", "wider_foldl_conditional", "wider_foldl_hash",
        "wider_foldl_union") {
    show(name, call_function(name));
}
foreach string name in ("overload_foldl", "overload_foldr") {
    foreach list<int> l in ((cast<list<int>>(()), (1, 2))) {
        show(name, call_function(name, l));
    }
}
foreach string name in (
        "cond_right", "cond_left", "cond_foldr", "cond_both", "cond_nested", "sum", "sum_three", "difference",
        "product", "sum_cond", "cond_sum", "sum_optional", "optional_sum", "difference_optional",
        "product_optional", "sum_select", "select_sum", "sum_one", "sum_variable", "quotient", "cond_variable",
        "sum_variables") {
    foreach string kind in ("operand_hash_", "operand_list_") {
        show(kind + name, call_function(kind + name, cast<list<int>>(()), 3, NOTHING, False));
        show(kind + name, call_function(kind + name, (1, 2), 3, 4, True));
    }
}
{
    hash<string, int> k = {};
    OperandClass o();
    hash<OperandHash> h();
    foreach bool ok in (False, True) {
        list<int> l = ok ? (1, 2) : cast<list<int>>(());
        if (ok) {
            o.setMember(4);
            OperandClass::s = 4;
            operand_global = 4;
            h.m = 4;
            k.m = 4;
        }
        foreach string name in (
                "sum_element", "sum_member", "difference_member", "product_member", "sum_static", "sum_global",
                "sum_local", "difference_local", "product_local", "sum_hashdecl", "sum_key") {
            foreach string kind in ("unset_hash_", "unset_list_") {
                show(kind + name, call_function(kind + name, l, o, h, k, ok));
            }
        }
        foreach string name in (
                "element", "member", "static", "global", "local", "hashdecl", "key") {
            show("unset_hash_left_" + name, call_function("unset_hash_left_" + name, l, o, h, k, ok));
        }
    }
}
show("operand_typed_sum_variable", operand_typed_sum_variable(cast<list<int>>(()), 3));
show("operand_typed_sum_variable", operand_typed_sum_variable((1, 2), 3));
foreach string name in ("operand_float_cond", "operand_float_sum") {
    show(name, call_function(name, cast<list<float>>(()), False));
    show(name, call_function(name, (1.0, 2.5), True));
}
foreach string name in ("overload_cond", "overload_sum") {
    show(name, call_function(name, cast<list<int>>(()), False));
    show(name, call_function(name, (1, 2), True));
}
show("overload_plain", overload_plain(3));
show("overload_int_only", overload_int_only((1, 2)));
show("always_foldl_single", always_foldl_single(5));
show("always_foldr_single", always_foldr_single(5));
show("always_select_list", always_select_list((1, 2)));
show("always_select_list", always_select_list((1,)));
show("always_select_iterator", always_select_iterator(new ListIterator((1, 2))));

# a literal with an element of a wrong type is refused when it is parsed, whether the literal is assigned or returned
sub parse_only(string name, string code) {
    try {
        Program p(PO_MODERN);
        p.parse(code, name);
        printf("parse %s: accepted\n", name);
    } catch (hash<ExceptionInfo> ex) {
        printf("parse %s: %s\n", name, ex.err);
    }
}

{
    hash<string, string> operators = {
        "foldl int": "foldl $1 + $2, i",
        "foldr int": "foldr $1 + $2, i",
        "foldl list": "foldl $1 + $2, l",
        "foldr list": "foldr $1 + $2, l",
        "select list": "select l, $1 > 5",
        "select softlist": "select s, $1 > 5",
        "select int": "select i, $1 > 5",
    };
    foreach hash<auto> h in (operators.pairIterator()) {
        string args = "(int i, list<int> l, softlist<int> s)";
        string right = h.key =~ /list$/ && h.key =~ /^select/ ? "list<int>" : "int";
        foreach string type in ("date", right) {
            string label = h.key + (type == "date" ? ", wrong type" : ", right type");
            parse_only(label + ", assigned",
                sprintf("nothing sub f%s { hash<string, %s> h = {\"a\": (%s)}; }", args, type, h.value));
            parse_only(label + ", returned",
                sprintf("hash<string, %s> sub f%s { return {\"a\": (%s)}; }", type, args, h.value));
        }
    }
}
