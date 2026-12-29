%modern
# the cases of element-read-release.qtest: a statement reads an element of a list, a hash or an object that a local
# holds and assigns the local another value later: the other elements are destroyed at the assignment, as the AST
# interpreter borrows the container from the variable, in every execution mode and on every tier (qore#10130); see
# design/temporary-lifetime.md

# Copyright (C) 2026 Qore Technologies, s.r.o.

our list<string> events;

class E {
    public {
        string n;
        *E next_e;
    }

    constructor(string n, *E next_e) {
        self.n = n;
        self.next_e = next_e;
    }

    destructor() {
        events += "~" + n;
    }

    string m(auto v) {
        return "m";
    }
}

string sub mark() {
    events += "mark";
    return "";
}

# list elements by a constant and by a variable index
sub c_index() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = l[0].m() + (l = ()) + mark();
}

sub c_index_typed() {
    list<E> l = (new E("0"), new E("1"));
    auto s = l[0].m() + (l = ()) + mark();
}

sub c_index_untyped() {
    auto l = (new E("0"), new E("1"));
    auto s = l[0].m() + (l = NOTHING) + mark();
}

sub c_index_variable() {
    list<auto> l = (new E("0"), new E("1"));
    int i = 0;
    auto s = l[i].m() + (l = ()) + mark();
}

sub c_index_last() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = l[-1].m() + (l = ()) + mark();
}

sub c_index_value() {
    list<auto> l = (1, new E("1"));
    auto s = l[0] + (l = ()).size() + mark();
}

sub c_index_none() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = (l[5] ?? 1) + (l = ()).size() + mark();
}

sub c_index_exists() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = (exists l[0]) + (l = ()) + mark();
}

sub c_index_nested() {
    list<auto> l = ((new E("0"),), (new E("1"),));
    auto s = l[0][0].m() + (l = ()) + mark();
}

sub c_index_ternary() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = (l.size() == 2 ? l[0] : l[1]).m() + (l = ()) + mark();
}

# a list with several indexes
sub c_index_list() {
    list<auto> l = (new E("0"), new E("1"), new E("2"));
    auto s = l[0, 1].size() + (l = ()).size() + mark();
}

# the list is an index itself
sub c_index_operand() {
    list<auto> l = (0, new E("1"));
    list<auto> v = (5, 6);
    auto s = v[l[0]] + (l = ()).size() + mark();
}

# members of a hash
sub c_member() {
    hash<auto> h = {"a": new E("0"), "b": new E("1")};
    auto s = h.a.m() + (h = {}).size() + mark();
}

sub c_member_variable() {
    hash<auto> h = {"a": new E("0"), "b": new E("1")};
    string k = "a";
    auto s = h{k}.m() + (h = {}).size() + mark();
}

sub c_member_value() {
    hash<auto> h = {"a": 1, "b": new E("1")};
    auto s = h.a + (h = {}).size() + mark();
}

sub c_member_nested() {
    hash<auto> h = {"a": {"a": new E("0")}, "b": new E("1")};
    auto s = h.a.a.m() + (h = {}).size() + mark();
}

sub c_member_slice() {
    hash<auto> h = {"a": new E("0"), "b": new E("1")};
    auto s = h{"a",}.size() + (h = {}).size() + mark();
}

sub c_member_untyped() {
    auto h = {"a": new E("0"), "b": new E("1")};
    auto s = h.a.m() + (h = NOTHING) + mark();
}

# a member and an element of it
sub c_member_index() {
    hash<auto> h = {"a": (new E("0"), new E("1")), "b": new E("2")};
    auto s = h.a[0].m() + (h = {}).size() + mark();
}

# a member of an object
sub c_object_member() {
    *E o = new E("1", new E("0"));
    auto s = o.next_e.m() + (o = NOTHING) + mark();
}

# in a try block, where the access can end its block
sub c_try_index() {
    try {
        list<auto> l = (new E("0"), new E("1"));
        auto s = l[0].m() + (l = ()) + mark();
    } catch () {
        events += "caught";
    }
}

sub c_try_member() {
    try {
        hash<auto> h = {"a": new E("0"), "b": new E("1")};
        auto s = h.a.m() + (h = {}).size() + mark();
    } catch () {
        events += "caught";
    }
}

sub c_try_member_variable() {
    try {
        auto h = {"a": new E("0"), "b": new E("1")};
        string k = "a";
        auto s = h{k}.m() + (h = NOTHING) + mark();
    } catch () {
        events += "caught";
    }
}

# an access that raises an exception: the variable keeps the object until its block ends
sub c_try_raise() {
    try {
        auto o = new E("0");
        auto s = o.none.m() + (o = NOTHING) + mark();
    } catch () {
        events += "caught";
    }
}

# each iteration of a loop
sub c_loop() {
    for (int i = 0; i < 2; ++i) {
        list<auto> l = (new E(i + "a"), new E(i + "b"));
        auto s = l[0].m() + (l = ()) + mark();
    }
}

# two reads before the assignment, and one after it
sub c_two() {
    list<auto> l = (new E("0"), new E("1"), new E("2"));
    auto s = l[0].m() + l[1].m() + (l = (new E("3"),)) + l[0].m() + mark();
}

# the arguments of the call assign the variable: the element is the receiver, which the call holds
sub c_argument() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = l[0].m(l = ()) + mark();
}

# no assignment in the statement
sub n_no_write() {
    list<auto> l = (new E("0"), new E("1"));
    auto s = l[0].m() + mark();
    events += "end";
}

# a read through a reference gives a reference of its own to the list, which the statement holds
sub by_reference(reference<list<auto>> l) {
    auto s = l[0].m() + (l = ()) + mark();
    events += "end";
}

sub n_reference() {
    list<auto> l = (new E("0"), new E("1"));
    by_reference(\l);
}

# another variable has the list
sub n_shared() {
    list<auto> l = (new E("0"), new E("1"));
    list<auto> x = l;
    auto s = l[0].m() + (l = ()) + mark();
    events += "end";
}

#! the cases, run in this order in each round
hash<string, code> Cases = {
    "index": \c_index(),
    "index typed": \c_index_typed(),
    "index untyped": \c_index_untyped(),
    "index variable": \c_index_variable(),
    "index last": \c_index_last(),
    "index value": \c_index_value(),
    "index none": \c_index_none(),
    "index exists": \c_index_exists(),
    "index nested": \c_index_nested(),
    "index ternary": \c_index_ternary(),
    "index list": \c_index_list(),
    "index operand": \c_index_operand(),
    "member": \c_member(),
    "member variable": \c_member_variable(),
    "member value": \c_member_value(),
    "member nested": \c_member_nested(),
    "member slice": \c_member_slice(),
    "member untyped": \c_member_untyped(),
    "member index": \c_member_index(),
    "object member": \c_object_member(),
    "try index": \c_try_index(),
    "try member": \c_try_member(),
    "try member variable": \c_try_member_variable(),
    "try raise": \c_try_raise(),
    "loop": \c_loop(),
    "two": \c_two(),
    "argument": \c_argument(),
    "no write": \n_no_write(),
    "reference": \n_reference(),
    "shared": \n_shared(),
};

# three rounds through call references: with JIT and tiered execution, the first one runs the IR interpreter and the
# others native code (see receiver-guard-release/receiver-guard-cases.q)
for (int round = 0; round < 3; ++round) {
    foreach hash<auto> c in (Cases.pairIterator()) {
        events = ();
        c.value();
        string s = foldl $1 + " " + $2, events;
        printf("%s: %s\n", c.key, s);
    }
}
