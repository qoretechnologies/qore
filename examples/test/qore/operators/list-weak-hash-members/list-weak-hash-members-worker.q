# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads members of the elements of typed lists of hashes with map, select, foldl and foldr; each form reads a list of
# hashes, a list of weak references to the same hashes, and a list with a hash and a weak reference; prints the type
# and value of each result, which list-weak-hash-members.qtest checks
%modern
%allow-weak-references

hashdecl Item {
    float n = 0.0;
    string s = "";
    bool b = False;
}

class Source {
    list<hash<string, int>> get() {
        return ();
    }
}

# the override has no declared type, so the values can have any type, or a key can have no value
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

auto sub override_map(Source source) {
    return map $1.n, source.get();
}

auto sub override_map_add(Source source) {
    return map $1.n + 3, source.get();
}

auto sub override_map_multiply(Source source) {
    return map $1.n * 2, source.get();
}

auto sub override_hash_map(Source source) {
    return map {$1.n: $1.m}, source.get();
}

auto sub int_map(list<hash<string, int>> l) {
    return map $1.n, l;
}

auto sub int_map_subscript(list<hash<string, int>> l) {
    return map $1{"n"}, l;
}

auto sub int_map_add(list<hash<string, int>> l) {
    return map $1.n + 3, l;
}

auto sub int_map_add_left(list<hash<string, int>> l) {
    return map 3 + $1.n, l;
}

auto sub int_map_subtract(list<hash<string, int>> l) {
    return map $1.n - 1, l;
}

auto sub int_map_multiply(list<hash<string, int>> l) {
    return map $1.n * 2, l;
}

auto sub int_map_multiply_left(list<hash<string, int>> l) {
    return map 2 * $1.n, l;
}

auto sub int_map_if(list<hash<string, int>> l) {
    return map $1.n, l, $1.n > 1;
}

auto sub int_hash_map(list<hash<string, int>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub int_hash_map_same(list<hash<string, int>> l) {
    return map {$1.n: $1.n}, l;
}

auto sub int_select_positive(list<hash<string, int>> l) {
    return select l, $1.n > 0;
}

auto sub int_select(list<hash<string, int>> l) {
    return select l, $1.n > 1;
}

auto sub int_foldl_map(list<hash<string, int>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub int_foldr_map(list<hash<string, int>> l) {
    return foldr $1 - $2, (map $1.n, l);
}

auto sub int_max_map(list<hash<string, int>> l) {
    return max(map $1.n, l);
}

auto sub float_map(list<hash<string, float>> l) {
    return map $1.n, l;
}

auto sub float_map_add(list<hash<string, float>> l) {
    return map $1.n + $1.m, l;
}

auto sub float_hash_map(list<hash<string, float>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub float_select_positive(list<hash<string, float>> l) {
    return select l, $1.n > 0.0;
}

auto sub float_foldl_map(list<hash<string, float>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub float_foldl_map_if(list<hash<string, float>> l) {
    return foldl $1 + $2, (map $1.n, l, exists $1);
}

auto sub float_foldr_map(list<hash<string, float>> l) {
    return foldr $1 - $2, (map $1.n, l);
}

auto sub float_foldl_map_if_member(list<hash<string, float>> l) {
    return foldl $1 + $2, (map $1.m, l, $1.n);
}

auto sub string_map(list<hash<string, string>> l) {
    return map $1.n, l;
}

auto sub string_hash_map(list<hash<string, string>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub string_foldl_map(list<hash<string, string>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub string_foldr_map(list<hash<string, string>> l) {
    return foldr $1 + $2, (map $1.n, l);
}

auto sub auto_map(list<hash<auto>> l) {
    return map $1.n, l;
}

auto sub auto_map_add(list<hash<auto>> l) {
    return map $1.n + 1, l;
}

auto sub auto_map_multiply(list<hash<auto>> l) {
    return map $1.n * 2, l;
}

auto sub auto_hash_map(list<hash<auto>> l) {
    return map {$1.n: $1.m}, l;
}

auto sub auto_hash_map_same(list<hash<auto>> l) {
    return map {$1.n: $1.n}, l;
}

auto sub auto_select_positive(list<hash<auto>> l) {
    return select l, $1.n > 0;
}

auto sub auto_foldl_map(list<hash<auto>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub auto_foldr_map(list<hash<auto>> l) {
    return foldr $1 - $2, (map $1.n, l);
}

auto sub auto_foldl_map_add(list<hash<auto>> l) {
    return foldl $1 + $2, (map $1.n + $1.n, l);
}

auto sub hashdecl_map(list<hash<Item>> l) {
    return map $1.n, l;
}

auto sub hashdecl_hash_map(list<hash<Item>> l) {
    return map {$1.s: $1.n}, l;
}

auto sub hashdecl_select_positive(list<hash<Item>> l) {
    return select l, $1.n > 0.0;
}

auto sub hashdecl_foldl_map(list<hash<Item>> l) {
    return foldl $1 + $2, (map $1.n, l);
}

auto sub hashdecl_foldl_join(list<hash<Item>> l) {
    return foldl $1 + $2, (map $1.s, l);
}

auto sub hashdecl_truth(list<hash<Item>> l) {
    return map ($1.b ? 1 : 0), l;
}

auto sub hashdecl_foldl_map_if_member(list<hash<Item>> l) {
    return foldl $1 + $2, (map $1.n, l, $1.b);
}

auto sub hashdecl_foldl_map_if_not_member(list<hash<Item>> l) {
    return foldl $1 + $2, (map $1.n, l, !$1.b);
}

auto sub hashdecl_foldl_truth(list<hash<Item>> l) {
    return foldl $1 + $2, (map ($1.b ? "yes" : "no"), l);
}

# shows the types of the elements of a list and not the type of the list, which the execution modes declare differently
string sub type_name(auto v) {
    if (v.typeCode() != NT_LIST) {
        return v.fullType();
    }
    string rv;
    foreach auto e in (v) {
        rv += (rv.val() ? ", " : "") + e.fullType();
    }
    return "list of " + rv;
}

sub show(string name, string kind, auto v) {
    printf("%s, %s: %s %y\n", name, kind, type_name(v), v);
}

sub test_int() {
    hash<string, code> forms = {
        "int_map": \int_map(),
        "int_map_subscript": \int_map_subscript(),
        "int_map_add": \int_map_add(),
        "int_map_add_left": \int_map_add_left(),
        "int_map_subtract": \int_map_subtract(),
        "int_map_multiply": \int_map_multiply(),
        "int_map_multiply_left": \int_map_multiply_left(),
        "int_map_if": \int_map_if(),
        "int_hash_map": \int_hash_map(),
        "int_hash_map_same": \int_hash_map_same(),
        "int_select_positive": \int_select_positive(),
        "int_select": \int_select(),
        "int_foldl_map": \int_foldl_map(),
        "int_foldr_map": \int_foldr_map(),
        "int_max_map": \int_max_map(),
    };
    hash<string, int> a = {"n": 1, "m": 5};
    hash<string, int> b = {"n": 2, "m": 6};
    list<hash<string, int>> hashes = (a, b);
    list<hash<string, int>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<string, int>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "hashes", form(hashes));
        show(i.key, "weak references", form(weak));
        show(i.key, "both", form(mixed));
    }
}

sub test_float() {
    hash<string, code> forms = {
        "float_map": \float_map(),
        "float_map_add": \float_map_add(),
        "float_hash_map": \float_hash_map(),
        "float_select_positive": \float_select_positive(),
        "float_foldl_map": \float_foldl_map(),
        "float_foldl_map_if": \float_foldl_map_if(),
        "float_foldl_map_if_member": \float_foldl_map_if_member(),
        "float_foldr_map": \float_foldr_map(),
    };
    hash<string, float> a = {"n": 1.5, "m": 0.25};
    hash<string, float> b = {"n": 2.5, "m": 0.5};
    list<hash<string, float>> hashes = (a, b);
    list<hash<string, float>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<string, float>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "hashes", form(hashes));
        show(i.key, "weak references", form(weak));
        show(i.key, "both", form(mixed));
    }
}

sub test_string() {
    hash<string, code> forms = {
        "string_map": \string_map(),
        "string_hash_map": \string_hash_map(),
        "string_foldl_map": \string_foldl_map(),
        "string_foldr_map": \string_foldr_map(),
    };
    hash<string, string> a = {"n": "a", "m": "x"};
    hash<string, string> b = {"n": "b", "m": "y"};
    list<hash<string, string>> hashes = (a, b);
    list<hash<string, string>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<string, string>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "hashes", form(hashes));
        show(i.key, "weak references", form(weak));
        show(i.key, "both", form(mixed));
    }
}

sub test_auto() {
    hash<string, code> forms = {
        "auto_map": \auto_map(),
        "auto_map_add": \auto_map_add(),
        "auto_map_multiply": \auto_map_multiply(),
        "auto_hash_map": \auto_hash_map(),
        "auto_hash_map_same": \auto_hash_map_same(),
        "auto_select_positive": \auto_select_positive(),
        "auto_foldl_map": \auto_foldl_map(),
        "auto_foldr_map": \auto_foldr_map(),
        "auto_foldl_map_add": \auto_foldl_map_add(),
    };
    hash<auto> a = {"n": 1, "m": "x"};
    hash<auto> b = {"n": 2, "m": "y"};
    list<hash<auto>> hashes = (a, b);
    list<hash<auto>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<auto>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "hashes", form(hashes));
        show(i.key, "weak references", form(weak));
        show(i.key, "both", form(mixed));
    }
}

sub test_hashdecl() {
    hash<string, code> forms = {
        "hashdecl_map": \hashdecl_map(),
        "hashdecl_hash_map": \hashdecl_hash_map(),
        "hashdecl_select_positive": \hashdecl_select_positive(),
        "hashdecl_foldl_map": \hashdecl_foldl_map(),
        "hashdecl_foldl_join": \hashdecl_foldl_join(),
        "hashdecl_truth": \hashdecl_truth(),
        "hashdecl_foldl_map_if_member": \hashdecl_foldl_map_if_member(),
        "hashdecl_foldl_map_if_not_member": \hashdecl_foldl_map_if_not_member(),
        "hashdecl_foldl_truth": \hashdecl_foldl_truth(),
    };
    hash<Item> a = <Item>{"n": 1.5, "s": "a", "b": True};
    hash<Item> b = <Item>{"n": 2.5, "s": "b"};
    list<hash<Item>> hashes = (a, b);
    list<hash<Item>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<Item>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "hashes", form(hashes));
        show(i.key, "weak references", form(weak));
        show(i.key, "both", form(mixed));
    }
}

# the values have a type that names a declaration of the program, and each one replaces the one before it: the result
# has the type of the values, whichever of them it keeps
sub test_declared_values() {
    code form = \auto_hash_map();
    hash<auto> a = {"n": "key", "m": <Item>{"n": 1.5, "s": "a"}};
    hash<auto> b = {"n": "key", "m": <Item>{"n": 2.5, "s": "b"}};
    list<hash<auto>> hashes = (a, b);
    list<hash<auto>> weak = ();
    weak[0] := a;
    weak[1] := b;
    list<hash<auto>> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    show("declared_hash_map", "hashes", form(hashes));
    show("declared_hash_map", "weak references", form(weak));
    show("declared_hash_map", "both", form(mixed));
}

# the declared type of the method that gives the list does not prove that every key has a value
sub test_override() {
    hash<string, code> forms = {
        "override_map": \override_map(),
        "override_map_add": \override_map_add(),
        "override_map_multiply": \override_map_multiply(),
        "override_hash_map": \override_hash_map(),
    };
    hash<auto> a = {"n": 1, "m": 5};
    hash<auto> b = {"n": NOTHING, "m": NOTHING};
    hash<auto> c = {"n": 0, "m": 7};
    list<auto> weak = ();
    weak[0] := a;
    weak[1] := b;
    weak[2] := c;
    list<auto> mixed = ();
    mixed[0] = a;
    mixed[1] := b;
    mixed[2] = c;
    foreach hash<auto> i in (forms.pairIterator()) {
        code form = i.value;
        show(i.key, "weak references", form(new OtherSource(weak)));
        show(i.key, "both", form(new OtherSource(mixed)));
    }
}

# select gives the hash that a weak reference designates, not the reference: the result keeps the hash as it was
sub test_select_keeps_hash() {
    hash<string, int> a = {"n": 1, "m": 5};
    list<hash<string, int>> weak = ();
    weak[0] := a;
    auto selected = int_select_positive(weak);
    a.n = 2;
    printf("selected hash after a change of the variable: %y\n", selected);
    delete a;
    printf("selected hash after the end of the variable: %y\n", selected);
}

test_int();
test_float();
test_string();
test_auto();
test_hashdecl();
test_declared_values();
test_override();
test_select_keeps_hash();
