# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads an element of a list or hash with functions that only return it, prints the type of the element and stores a
# string in it, many times, so that compiled code runs in every execution mode; prints each different result, which
# AOTCollectionElementParam.qtest checks
%modern

const Rounds = 200;

hashdecl Decl {
    list<int> l = (1, 2);
}

auto sub plain_key(hash a) { return a.k; }
auto sub plain_brace(hash a) { return a{"k"}; }
auto sub any_key(hash<string, any> a) { return a.k; }
any sub plain_key_any(hash a) { return a.k; }
auto sub plain_decl_member(hash a) { return a.l; }
auto sub plain_index(list a, int i) { return a[i]; }
auto sub any_index(list<any> a, int i) { return a[i]; }
auto sub auto_key(hash<auto> a) { return a.k; }
auto sub auto_index(list<auto> a, int i) { return a[i]; }
auto sub typed_key(hash<string, list<int>> a) { return a.k; }
auto sub typed_index(list<list<int>> a, int i) { return a[i]; }
auto sub nested_key(hash<string, list<any>> a) { return a.k; }
auto sub nested_index(list<hash<string, any>> a, int i) { return a[i]; }
int sub plain_size(list a) { return a.size(); }

# the type of the element, and whether it takes a string
string sub check(auto v) {
    string type = v.fullType();
    try {
        switch (v.typeCode()) {
            case NT_LIST: v[0] = "x"; break;
            case NT_HASH: v.k = "x"; break;
            default: return type;
        }
    } catch (hash<ExceptionInfo> ex) {
        return type + " " + ex.err;
    }
    return type + " stored";
}

# the parameter is a plain hash, which has no error for a key that it does not have
string sub missing_member(hash<Decl> hd) {
    try {
        return check(plain_key(hd));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

list<string> sub keys_of_plain() {
    hash<string, list<int>> hli = {"k": (1, 2)};
    hash<string, hash<string, int>> hhi = {"k": {"k": 1}};
    hash<string, int> hi = {"k": 1};
    hash<Decl> hd();
    return (check(plain_key(hli)), check(plain_key(hhi)), check(plain_brace(hli)), check(any_key(hli)),
        check(plain_key_any(hli)), check(plain_decl_member(hd)), check(plain_key(hi)), missing_member(hd));
}

list<string> sub elements_of_plain() {
    list<list<int>> lli = ((1, 2), (3, 4));
    list<hash<string, int>> lhi = ({"k": 1}, {"k": 2});
    list<int> li = (1, 2);
    list<hash<Decl>> ld = (new hash<Decl>(), new hash<Decl>());
    return (check(plain_index(lli, 0)), check(plain_index(lhi, 1)), check(plain_index(ld, 0)),
        check(any_index(lli, -1)), check(any_index(lhi, 0)), check(plain_index(li, 0)), check(plain_index(li, 2)));
}

# the element keeps the type that it has in the argument
list<string> sub kept() {
    hash<string, list<int>> hli = {"k": (1, 2)};
    list<list<int>> lli = ((1, 2), (3, 4));
    return (check(auto_key(hli)), check(auto_index(lli, 0)), check(typed_key(hli)), check(typed_index(lli, 0)));
}

# a parameter with a container type for its elements
list<string> sub nested() {
    hash<string, list<int>> hli = {"k": (1, 2)};
    list<hash<string, int>> lhi = ({"k": 1}, {"k": 2});
    return (check(nested_key(hli)), check(nested_index(lhi, 0)));
}

list<string> sub values() {
    list<list<int>> lli = ((1, 2), (3, 4));
    hash<string, list<int>> hli = {"k": (1, 2)};
    list<string> r = (sprintf("%y", plain_index(lli, 1)), sprintf("%y", plain_key(hli)), plain_size(lli).toString(),
        sprintf("%y", plain_index((5, 6), 1) == 6));
    return r + (lli.fullType(), hli.fullType());
}

sub rounds(string name, code c) {
    hash<string, bool> results;
    for (int i = 0; i < Rounds; ++i) {
        list<string> l = c();
        results{l.join(", ")} = True;
    }
    map printf("%s: %s\n", name, $1), keys results;
}

rounds("keys_of_plain", \keys_of_plain());
rounds("elements_of_plain", \elements_of_plain());
rounds("kept", \kept());
rounds("nested", \nested());
rounds("values", \values());
