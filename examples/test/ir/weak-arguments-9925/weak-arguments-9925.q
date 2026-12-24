#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# an argument that is a weak reference (an element of a list that map, select or a fold gives as $1): the code that is
# called reads its parameter more than once, or changes it (qore#9925); weak-arguments-9925.qtest runs it in every
# execution mode, where its output must be that of the AST interpreter; the argument is the number of rounds

%modern
%allow-weak-references
%disable-all-warnings

class Item {
    public {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }
}

# a value as a text
string sub text(auto v) {
    return v.typeCode() == NT_OBJECT ? "item " + v.name : sprintf("%y", v);
}

# the parameter is read
string sub three_reads(auto v) { return text(v) + text(v) + text(v); }
string sub read_twice(auto v) { return sprintf("%y %y", v.typeCode(), v.typeCode()); }
string sub type_then_value(auto v) { if (v.typeCode() == NT_LIST) { return "list of " + v.size(); } return text(v); }
string sub in_local(auto v) { auto a = v; auto b = v; return text(a) + text(b) + text(v); }
string sub in_loop(auto v) { string r = ""; for (int i = 0; i < 3; ++i) { r += text(v); } return r; }
string sub in_branches(auto v) { if (v) { return text(v); } else { return "none " + text(v); } }
string sub in_handler(auto v) { string r = text(v); { on_exit r += text(v); r += "+"; } return r + text(v); }
string sub in_closure(auto v) { code c = string sub () { return text(v); }; return c() + text(v) + c(); }
string sub after_call(auto v) { string r = text(v); gc(); return r + text(v); }
string sub given_on(auto v) { return three_reads(v) + text(v); }
string sub in_container(auto v) { list<auto> l = (v, v); hash<auto> h = {"a": v}; return text(l) + text(h) + text(v); }
string sub two_parameters(auto v, auto w) { return text(v) + text(w) + text(w) + text(v); }
string sub with_default(auto v, int n = 2) { string r = ""; while (n--) { r += text(v); } return r; }
string sub recursive(auto v, int n) { return n ? recursive(v, n - 1) + text(v) : text(v); }
string sub is_nested(auto v) { return v.typeCode() == NT_LIST ? (map is_nested($1), v).join(",") : text(v); }
string sub in_exception(auto v) {
    try {
        if (v) { throw "ERR", text(v), v; }
    } catch (hash<ExceptionInfo> ex) {
        return ex.desc + text(ex.arg) + text(v);
    }
    return text(v);
}

# the parameter is assigned or changed
string sub assigned(auto v) { string r = text(v); v = 5; return r + text(v) + text(v); }
string sub assigned_in_branch(auto v, int n) { string r = text(v); if (n) { v = 5; } return r + text(v) + text(v); }
string sub unset(auto v) { string r = text(v); v = NOTHING; return r + text(v) + text(v); }
string sub changed(auto v) {
    string r = text(v);
    if (v.typeCode() == NT_HASH) {
        v.added = 1;
    } else if (v.typeCode() == NT_LIST) {
        push v, "added";
    }
    return r + text(v) + text(v);
}

# a parameter with a type
string sub typed_hash(hash<auto> v) { return text(v) + text(v) + v.size(); }
string sub typed_list(list<auto> v) { return text(v) + text(v) + v.size(); }
string sub typed_object(object v) { return text(v) + text(v) + v.name; }
string sub typed_class(Item v) { return text(v) + text(v) + v.name; }
string sub typed_optional(*object v) { return text(v) + text(v); }
string sub typed_any(any v) { return text(v) + text(v); }
string sub typed_changed(hash<auto> v) { string r = text(v); v.added = 1; return r + text(v); }
string sub overloaded(hash<auto> v) { return "hash " + text(v) + text(v); }
string sub overloaded(list<auto> v) { return "list " + text(v) + text(v); }
string sub overloaded(object v) { return "object " + text(v) + text(v); }
string sub overloaded(softstring v) { return "string " + v + v; }

sub gc() {
}

class Calls {
    string method(auto v) { return text(v) + text(v) + text(v); }
    static string staticMethod(auto v) { return text(v) + text(v) + text(v); }
}

string sub calls(auto l) {
    string r = "";
    r += "three " + (map three_reads($1), l).join(";") + "\n";
    r += "types " + (map read_twice($1), l).join(";") + "\n";
    r += "type " + (map type_then_value($1), l).join(";") + "\n";
    r += "local " + (map in_local($1), l).join(";") + "\n";
    r += "loop " + (map in_loop($1), l).join(";") + "\n";
    r += "branch " + (map in_branches($1), l).join(";") + "\n";
    r += "handler " + (map in_handler($1), l).join(";") + "\n";
    r += "closure " + (map in_closure($1), l).join(";") + "\n";
    r += "call " + (map after_call($1), l).join(";") + "\n";
    r += "given " + (map given_on($1), l).join(";") + "\n";
    r += "container " + (map in_container($1), l, $1.typeCode() != NT_OBJECT).join(";") + "\n";
    r += "two " + (map two_parameters($1, $1), l).join(";") + "\n";
    r += "default " + (map with_default($1), l).join(";") + "\n";
    r += "recursive " + (map recursive($1, 2), l).join(";") + "\n";
    r += "nested " + is_nested(l) + "\n";
    r += "exception " + (map in_exception($1), l).join(";") + "\n";
    Calls c();
    r += "method " + (map c.method($1), l).join(";") + "\n";
    r += "static " + (map Calls::staticMethod($1), l).join(";") + "\n";
    code f = string sub (auto v) { return text(v) + text(v) + text(v); };
    r += "code " + (map f($1), l).join(";") + "\n";
    code g = \three_reads();
    r += "reference " + (map g($1), l).join(";") + "\n";
    r += "fold " + (foldl three_reads($1) + three_reads($2), l) + "\n";
    r += "select " + (select l, three_reads($1).size() > 0).size() + "\n";
    r += "hash " + (map {$#.toString(): three_reads($1)}, l){"0"} + "\n";
    foreach auto e in (l) { r += "each " + three_reads(e) + "\n"; }
    r += "element " + three_reads(l[0]) + "\n";
    return r;
}

string sub types(auto l) {
    string r = "";
    r += "hash " + (map typed_hash($1), l, $1.typeCode() == NT_HASH).join(";") + "\n";
    r += "list " + (map typed_list($1), l, $1.typeCode() == NT_LIST).join(";") + "\n";
    r += "object " + (map typed_object($1), l, $1.typeCode() == NT_OBJECT).join(";") + "\n";
    r += "class " + (map typed_class($1), l, $1.typeCode() == NT_OBJECT).join(";") + "\n";
    r += "optional " + (map typed_optional($1), l, $1.typeCode() == NT_OBJECT).join(";") + "\n";
    r += "any " + (map typed_any($1), l).join(";") + "\n";
    r += "changed " + (map typed_changed($1), l, $1.typeCode() == NT_HASH).join(";") + "\n";
    r += "overloaded " + (map overloaded($1), l).join(";") + "\n";
    hash<auto!> h = {"n": 1};
    h.k := l[0];
    r += "values " + (map three_reads($1), h.values()).join(";") + "\n";
    r += "pairs " + (map three_reads($1.value), h.pairIterator()).join(";") + "\n";
    r += "iterator " + (map three_reads($1), l.iterator()).join(";") + "\n";
    return r;
}

string sub changes(auto l) {
    string r = "";
    r += "assigned " + (map assigned($1), l).join(";") + "\n";
    r += "assigned in branch " + (map assigned_in_branch($1, $#), l).join(";") + "\n";
    r += "unset " + (map unset($1), l).join(";") + "\n";
    return r;
}

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    hash<auto> h = {"a": i};
    list<auto> k = (i, "b");
    Item o("item");
    list<auto!> weak_hash = (1, 2);
    weak_hash[0] := h;
    list<auto!> weak_list = (1, "x");
    weak_list[0] := k;
    list<auto!> weak_object = (1,);
    weak_object[0] := o;
    list<auto!> last = (1, "x");
    last[1] := h;
    foreach list<auto> l in ((weak_hash, weak_list, weak_object, last, (h, k))) {
        printf("%s%s%s", calls(l), types(l), changes(l));
    }
    # the weak references designate their containers as before
    printf("%y %y %s %y\n", weak_hash, weak_list, text(weak_object[0]), last);
    # a change through the parameter
    printf("%s %y %y\n", (map changed($1), weak_hash).join(";"), h, weak_hash);
    printf("%s %y %y\n", (map changed($1), weak_list).join(";"), k, weak_list);
    # the container has gone
    h = {"b": 2};
    k = ();
    o = new Item("other");
    foreach auto l in ((weak_hash, weak_list, last)) {
        string r;
        try { r = calls(l); } catch (hash<ExceptionInfo> ex) { r = ex.err + "\n"; }
        printf("%s", r);
    }
}
