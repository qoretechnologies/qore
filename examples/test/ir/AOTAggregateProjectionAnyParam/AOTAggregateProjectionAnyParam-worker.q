# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads a constant element of the list or hash that a function makes from its parameters, prints the type of the element
# and stores a string in it, many times, so that compiled code runs in every execution mode; prints each different
# result, which AOTAggregateProjectionAnyParam.qtest checks
%modern

const Rounds = 200;

hashdecl Decl {
    int k = 1;
}

class Counted {
    public {
        static int live = 0;
    }
    constructor() { ++live; }
    destructor() { --live; }
    list<auto> method(any a) { return (a, 2); }
    static list<auto> smethod(any a) { return (a, 2); }
}

list<auto> sub any_list(any a, any b) { return (a, b); }
hash<auto> sub any_hash(any a, any b) { return {"a": a, "b": b}; }
list<auto> sub nn_list(auto! a, auto! b) { return (a, b); }
hash<auto> sub nn_hash(auto! a, auto! b) { return {"a": a, "b": b}; }
list<auto> sub auto_list(auto a, auto b) { return (a, b); }
hash<auto> sub auto_hash(auto a, auto b) { return {"a": a, "b": b}; }
list<auto> sub plain_list(list a, int b) { return (a, b); }
hash<auto> sub plain_hash(hash a, int b) { return {"a": a, "b": b}; }
list<auto> sub typed_list(list<int> a, int b) { return (a, b); }
hash<auto> sub typed_hash(hash<string, int> a, int b) { return {"a": a, "b": b}; }
list<auto> sub list_any(list<any> a, int b) { return (a, b); }
hash<auto> sub hash_any(hash<string, any> a, int b) { return {"a": a, "b": b}; }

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

list<string> sub any_lists() {
    list<int> li = (1, 2);
    list<list<int>> lli = ((1, 2), (3, 4));
    list<hash<string, int>> lhi = ({"k": 1}, {"k": 2});
    hash<string, int> hi = {"k": 1};
    hash<string, list<int>> hli = {"k": (1, 2)};
    hash<Decl> hd();
    return (check(any_list(li, 1)[0]), check(any_list(lli, 1)[0]), check(any_list(lhi, 1)[0]),
        check(any_list(hi, 1)[0]), check(any_list(hli, 1)[0]), check(any_list(hd, 1)[0]), check(any_list(1, li)[1]),
        check(any_list(1, hi)[-1]), check(any_list(lli, 1)[0][0]), check(any_list(hli, 1)[0].k));
}

list<string> sub any_hashes() {
    list<int> li = (1, 2);
    list<list<int>> lli = ((1, 2), (3, 4));
    list<hash<string, int>> lhi = ({"k": 1}, {"k": 2});
    hash<string, int> hi = {"k": 1};
    hash<string, list<int>> hli = {"k": (1, 2)};
    hash<Decl> hd();
    return (check(any_hash(li, 1).a), check(any_hash(lli, 1).a), check(any_hash(lhi, 1).a), check(any_hash(hi, 1).a),
        check(any_hash(hli, 1).a), check(any_hash(hd, 1).a), check(any_hash(1, li).b), check(any_hash(1, hi){"b"}));
}

list<string> sub no_narrow() {
    list<int> li = (1, 2);
    hash<string, int> hi = {"k": 1};
    return (check(nn_list(li, 1)[0]), check(nn_list(hi, 1)[0]), check(nn_hash(li, 1).a), check(nn_hash(hi, 1).a));
}

# the element keeps the type of the argument
list<string> sub kept() {
    list<int> li = (1, 2);
    hash<string, int> hi = {"k": 1};
    hash<Decl> hd();
    return (check(auto_list(li, 1)[0]), check(auto_list(hi, 1)[0]), check(auto_list(hd, 1)[0]),
        check(auto_hash(li, 1).a), check(auto_hash(hi, 1).a), check(typed_list(li, 1)[0]),
        check(typed_hash(hi, 1).a));
}

list<string> sub containers() {
    list<int> li = (1, 2);
    list<list<int>> lli = ((1, 2), (3, 4));
    hash<string, int> hi = {"k": 1};
    return (check(plain_list(li, 1)[0]), check(plain_list(lli, 1)[0][1]), check(plain_hash(hi, 1).a),
        check(list_any(lli, 1)[0]), check(hash_any(hi, 1).a));
}

list<string> sub calls() {
    list<int> li = (1, 2);
    hash<string, int> hi = {"k": 1};
    Counted o();
    code c = list<auto> sub (any a) { return (a, 2); };
    int i = 0;
    auto assigned = any_list(li, 1)[0];
    list<auto> whole = any_list(hi, 1);
    return (check(o.method(li)[0]), check(Counted::smethod(hi)[0]), check(c(li)[0]), check(any_list(li, 1)[i]),
        check(assigned), check(whole[0]));
}

# the type of the argument is not known where the call is
list<string> sub untyped(auto v) {
    return (check(any_list(v, 1)[0]), check(any_hash(v, 1).a));
}

# values that are neither a list nor a hash
list<string> sub others() {
    Counted o();
    *list<int> none;
    return (check(any_list(1, 1)[0]), check(any_list("s", 1)[0]), check(any_list(2.5, 1)[0]),
        check(any_list(True, 1)[0]), check(any_hash(2026-12-25, 1).a), check(any_hash(o, 1).a),
        check(any_list(none, 1)[0]), check(any_list(li_or_nothing(True), 1)[0]));
}

*list<int> sub li_or_nothing(bool give) {
    return give ? (1, 2) : NOTHING;
}

# the argument keeps its type and value
list<string> sub arguments() {
    list<int> li = (1, 2);
    hash<string, int> hi = {"k": 1};
    check(any_list(li, 1)[0]);
    check(any_hash(hi, 1).a);
    return (sprintf("%s %y", li.fullType(), li), sprintf("%s %y", hi.fullType(), hi));
}

sub rounds(string name, code c) {
    hash<string, bool> results;
    for (int i = 0; i < Rounds; ++i) {
        list<string> l = c();
        results{l.join(", ")} = True;
    }
    map printf("%s: %s\n", name, $1), keys results;
}

rounds("any_lists", \any_lists());
rounds("any_hashes", \any_hashes());
rounds("no_narrow", \no_narrow());
rounds("kept", \kept());
rounds("containers", \containers());
rounds("calls", \calls());
list<int> untyped_list = (1, 2);
hash<string, int> untyped_hash = {"k": 1};
rounds("untyped", list<string> sub () { return untyped(untyped_list) + untyped(untyped_hash) + untyped("s"); });
rounds("others", \others());
rounds("arguments", \arguments());
printf("objects left: %d\n", Counted::live);
