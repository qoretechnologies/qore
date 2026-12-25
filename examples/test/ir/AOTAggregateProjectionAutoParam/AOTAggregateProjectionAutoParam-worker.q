# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# reads a constant element of the list or hash that a function makes from its untyped parameter, where the argument is a
# parameter that the caller does not use again, so that the call hands it over, and prints each result, which
# AOTAggregateProjectionAutoParam.qtest checks
%modern

class Counted {
    public {
        int v;
        static int live = 0;
    }
    constructor(int v) {
        self.v = v;
        ++live;
    }
    destructor() {
        --live;
    }
}

list<auto> sub in_list(string s, auto v) {
    return (s, v);
}
hash<string, auto> sub in_hash(auto v) {
    return {"a": v, "b": 2};
}

auto sub list_element(auto v) {
    return in_list("s", v)[1];
}
auto sub list_element_assigned(auto v) {
    auto r = in_list("s", v)[1];
    return r;
}
auto sub list_other_element(auto v) {
    return in_list("s", v)[0];
}
auto sub list_last_element(auto v) {
    return in_list("s", v)[-1];
}
auto sub list_size(auto v) {
    return in_list("s", v).size();
}
auto sub hash_member(auto v) {
    return in_hash(v).a;
}
auto sub hash_member_assigned(auto v) {
    auto r = in_hash(v).a;
    return r;
}
auto sub hash_brace(auto v) {
    return in_hash(v){"a"};
}
auto sub hash_other_member(auto v) {
    return in_hash(v).b;
}
auto sub hash_missing_member(auto v) {
    return in_hash(v).c;
}
auto sub hash_size(auto v) {
    return in_hash(v).size();
}
auto sub has_member(auto v) {
    return exists in_hash(v).a;
}

string sub text(auto v) {
    return v instanceof Counted ? sprintf("Counted %d", v.v) : sprintf("%y", v);
}

const Forms = ("list_element", "list_element_assigned", "list_other_element", "list_last_element", "list_size",
    "hash_member", "hash_member_assigned", "hash_brace", "hash_other_member", "hash_missing_member", "hash_size",
    "has_member");

hash<string, code> forms = {
    "list_element": \list_element(),
    "list_element_assigned": \list_element_assigned(),
    "list_other_element": \list_other_element(),
    "list_last_element": \list_last_element(),
    "list_size": \list_size(),
    "hash_member": \hash_member(),
    "hash_member_assigned": \hash_member_assigned(),
    "hash_brace": \hash_brace(),
    "hash_other_member": \hash_other_member(),
    "hash_missing_member": \hash_missing_member(),
    "hash_size": \hash_size(),
    "has_member": \has_member(),
};

foreach string name in (Forms) {
    code f = forms{name};
    printf("%s: %s", name, text(f(1)));
    printf(", %s", text(f(strmul("long text ", 3))));
    printf(", %s", text(f(1 << 60)));
    printf(", %s", text(f((1, 2))));
    printf(", %s\n", text(f(new Counted(5))));
}
printf("objects left: %d\n", Counted::live);
