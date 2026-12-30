#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# stores that make a list of an iterator, whose methods use the variable or the object written (qore#9672); prints one
# line for each check that fails and "<n> checks" at the end; the argument selects "locks" or "threads"

%modern
%allow-weak-references
%allow-opaque-references

hashdecl Decl {
    list<int> l;
    int i;
}

hashdecl Child inherits Decl {
    int k;
}

hashdecl Tree {
    *list<int> l;
    *union<hash<Tree>, hash<auto>> a;
    *union<hash<Tree>, hash<auto>> b;
}

hashdecl Shared {
    *list<int> l;
    *hash<Shared> a;
    *hash<Shared> b;
}

# hashdecls whose only lists are lists of the hashdecl itself; each is used by one form only, as what is known of a type
# must not depend on the type that is looked at first
hashdecl Node {
    *list<hash<Node>> kids;
}

hashdecl NodePlus {
    *list<hash<NodePlus>> kids;
}

hashdecl NodeList {
    *list<hash<NodeList>> kids;
}

hashdecl NodeUnion {
    *union<hash<string, int>, list<hash<NodeUnion>>> kids;
}

hashdecl NodeParent {
    *list<hash<NodeChild>> kids;
}

hashdecl NodeChild inherits NodeParent {
    int k;
}

# the values of most members cannot be read as an iterator
hashdecl Data {
    *list<int> l;
    *list<auto> data;
    *list<list<int>> ll;
}

hashdecl Mixed {
    *list<int> l;
    *reference<softint> r;
    auto data;
}

class Target {
    public {
        list<int> l;
        *list<int> n;
        list<softint> si;
        list<list<int>> ll = ();
        *list<list<int>> nl;
        hash<string, list<int>> h = {};
        *hash<string, list<int>> nh;
        hash<string, hash<string, list<int>>> hh = {};
        hash<Decl> d();
        hash<Child> c();
        hash<Mixed> m();
        hash<Tree> tree();
        hash<string, list<list<int>>> hl = {};
        hash<string, union<list<list<int>>, reference<softint>>> hu = {};
        hash<string, union<hash<string, list<int>>, reference<softint>>> hw = {};
        list<hash<string, list<int>>> lh = ();
        *list<hash<string, list<int>>> nlh;
        hash<string, union<list<int>, hash<auto>>> hx = {};
        list<hash<Decl>> ld = ();
        hash<string, list<hash<Decl>>> hd = {};
        hash<Shared> shared();
        list<hash<Shared>> ls = ();
        hash<Data> data();
        hash<Node> node();
        hash<NodePlus> node_plus();
        *list<hash<NodeList>> node_list;
        hash<NodeUnion> node_union();
        hash<NodeParent> node_parent();
        # push and unshift make a list of the first type that takes an empty one
        *union<list<list<int>>, hash<string, list<int>>> ul;
        *union<list<list<int>>, int> ui;
        *union<list<list<int>>, string> us;
        *union<list<hash<string, list<int>>>, hash<string, list<int>>> uh;
        hash<string, hash<string, hash<string, hash<string, hash<string, hash<string, list<int>>>>>>> h6 = {};
        # a container that a push makes gets the type of the first alternative that takes a list of its elements
        *union<hash<string, list<list<int>>>, hash<string, int>> nuh;
        *union<list<list<list<int>>>, list<int>> nul;
        *union<list<list<int>>, list<hash<string, list<int>>>> ull;
        list<softlist<int>> sl = ();
        hash<string, hash<Decl>> dh = {};
        auto a = {};
    }
    public {
        static list<int> s = ();
    }
}

#! members whose types have an alternative that keeps an iterator, or a list with one
class Keeper {
    public {
        *union<It, list<int>> u;
        *union<list<It>, list<list<int>>> ul;
    }
}

#! a value with an object and a list
hashdecl PeerInfo {
    *object peer;
    *list<int> l;
}

#! an iterator that can be in a cycle with another one
class Peer inherits It {
    public {
        *object peer;
        *list<int> l;
        list<hash<PeerInfo>> infos = ();
        hash<string, hash<PeerInfo>> hinfos = {};
        *union<Peer, list<int>> u;
        *union<list<Peer>, list<list<int>>> ul;
        list<list<int>> ll = ();
        hash<string, list<int>> h = {};
    }
}

#! makes a store into the first object of the list with an iterator, the second one, that is in a cycle with it, and
#! returns the number of locks that the store took with the lock of the target held
#! (always 0 in a build without debugging)
int sub nested_locks(code store) {
    # only the list holds the objects, as the release of an object needs its lock only if the object is known to be in a
    # cycle, and an object that a local variable holds is not looked at
    list<Peer> l = (new Peer(), new Peer());
    l[0].peer = l[1];
    l[1].peer = l[0];
    on_exit {
        # ends the cycle, also if the store has made another one
        remove l[0].peer;
        remove l[1].peer;
    }
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        store(l);
        return 0;
    }
    # debug-builtin-guard: returned above without Option::HAVE_LIBRARY_DEBUGGING
    hash<auto> scan = call_function("dbg_rset_scan", l, 0, True);
    if (scan.deferred || scan.failed || scan.skipped) {
        # the cycle is not known: the store would take no lock in any case
        return -1;
    }
    # debug-builtin-guard: returned above without Option::HAVE_LIBRARY_DEBUGGING
    call_function("dbg_lvalue_nested_locks");
    store(l);
    # debug-builtin-guard: returned above without Option::HAVE_LIBRARY_DEBUGGING
    return call_function("dbg_lvalue_nested_locks");
}

#! an object with an iterator in a list, and one in a member of any type, for += of an object
class NestedSource {
    public {
        auto ll;
        auto a;
    }

    constructor(It i) {
        ll = ((5,), i);
        a = i;
    }
}

#! an object with a member that is an iterator, for += of an object
class Source {
    public {
        auto l;
    }
    constructor(auto l) {
        self.l = l;
    }
}

#! an object that is added to a member of its own
class Own {
    public {
        auto a;
        auto l;
    }
}

#! an object with an iterator and a reference
class MixedSource inherits Source {
    public {
        auto r;
    }
    constructor(auto l) : Source(l) {
    }
}

#! an iterator with one member: += adds the member to a hash, and what the iterator gives to a list of lists
class MemberIterator inherits AbstractIterator {
    public {
        auto l;
        # not members of the object, which += would add as well
        static int i = 0;
        static int calls = 0;
        static *code on_next;
    }
    constructor(auto l) {
        self.l = l;
        i = calls = 0;
    }
    bool next() {
        ++calls;
        if (on_next) {
            on_next();
        }
        return ++i <= 3;
    }
    auto getValue() {
        return i * 10;
    }
    bool valid() {
        return i > 0 && i <= 3;
    }
}

our list<int> gl;
our hash<string, list<int>> gh = {};

int checks = 0;

sub check(string what, auto expected, auto actual) {
    ++checks;
    if (expected !== actual) {
        printf("%s: expected %y, got %y\n", what, expected, actual);
    }
}

sub run_code(code c, Queue q) {
    try {
        c();
        q.push("ok");
    } catch (hash<ExceptionInfo> ex) {
        q.push(ex.err);
    }
}

#! runs \a c in another thread and waits for it: it never ends if this thread holds the lock that \a c needs
string sub in_thread(code c) {
    Queue q();
    background run_code(c, q);
    return q.get();
}

#! gives 1, 2, 3; calls the code given each time that it is asked for the next value
class It inherits AbstractIterator {
    public {
        int i = 0;
        int calls = 0;
        *code on_next;
    }
    constructor(*code on_next) {
        self.on_next = on_next;
    }
    bool next() {
        ++calls;
        if (on_next) {
            on_next();
        }
        return ++i <= 3;
    }
    auto getValue() {
        return i;
    }
    bool valid() {
        return i > 0 && i <= 3;
    }
}

#! gives a value of the wrong type for list<int>
class Bad inherits It {
    auto getValue() {
        return i == 2 ? "x" : i;
    }
}

#! gives the same hash for each value of another iterator; the store does not convert the values of an iterator
class Hashes inherits AbstractIterator {
    private {
        It i;
        hash<auto> h;
    }
    constructor(It i, hash<auto> h) {
        self.i = i;
        self.h = h;
    }
    bool next() {
        return i.next();
    }
    auto getValue() {
        return h;
    }
    bool valid() {
        return i.valid();
    }
}

const L = (1, 2, 3);

# each form is a function, so that it runs in the execution mode of the run

sub s_member(Target t, It i) { t.l = i; }
sub s_or_nothing(Target t, It i) { t.n = i; }
sub s_softint(Target t, It i) { t.si = i; }
sub s_static(Target t, It i) { Target::s = i; }
sub s_hash_member(Target t, It i) { t.h.a = i; }
sub s_hash_key(Target t, It i) { string k = "a"; t.h{k} = i; }
sub s_hash(Target t, It i) { t.h = {"a": i, "b": (4,)}; }
sub s_hash_hash(Target t, It i) { t.hh.a.b = i; }
sub s_decl_member(Target t, It i) { t.d.l = i; }
sub s_element(Target t, It i) { t.ll[0] = i; }
sub s_list(Target t, It i) { t.ll = ((4,), i); }
sub s_push(Target t, It i) { push t.ll, i; }
sub s_push_nothing(Target t, It i) { push t.nl, i; }
sub s_push_nested(Target t, It i) { push t.lh, {"a": i}; }
sub s_push_nested_nothing(Target t, It i) { push t.nlh, {"a": i}; }
sub s_push_union(Target t, It i) { push t.ul, i; }
sub s_push_union_int(Target t, It i) { push t.ui, i; }
sub s_push_union_string(Target t, It i) { push t.us, i; }
sub s_push_union_hash(Target t, It i) { push t.uh, {"a": i}; }
sub s_unshift_union(Target t, It i) { unshift t.ul, i; }
sub s_unshift(Target t, It i) { unshift t.ll, i; }
sub s_unshift_nothing(Target t, It i) { unshift t.nl, i; }
sub s_splice(Target t, It i) { t.ll = ((4,), (5,)); splice t.ll, 1, 1, (i, (6,)); }
sub s_splice_one(Target t, It i) { splice t.ll, 0, 0, i; }
sub s_extract(Target t, It i) { t.ll = ((4,), (5,)); t.a = extract t.ll, 1, 1, (i, (6,)); }
sub s_plus(Target t, It i) { t.ll += i; }
sub s_plus_list(Target t, It i) { t.ll += (i, (4,)); }
sub s_plus_nothing(Target t, It i) { t.nl += (i, (4,)); }
sub s_plus_nested(Target t, It i) { t.lh += {"a": i}; }
sub s_plus_nested_nothing(Target t, It i) { t.nlh += {"a": i}; }
sub s_hash_plus(Target t, It i) { t.h += {"a": i, "b": (4,)}; }
sub s_hash_plus_nothing(Target t, It i) { t.nh += {"a": i}; }
sub s_union(Target t, It i) { t.hx.a = i; }
sub s_union_plus(Target t, It i) { t.hx += {"a": i, "b": {"c": 1}}; }
sub s_hash_plus_object(Target t, It i) { t.h += new Source(i); }
sub s_decl_plus(Target t, It i) { t.d += {"l": i, "i": 5}; }
sub s_child_plus(Target t, It i) { t.c += {"l": i, "k": 5}; }
sub s_mixed_plus(Target t, It i) { auto x = 1; t.m += {"l": i, "r": \x}; }
sub s_mixed_plus_object(Target t, It i) { auto x = 1; MixedSource s(i); s.r = \x; t.m += s; }
sub s_weak_mixed_plus_object(Target t, It i) { auto x = 1; MixedSource s(i); s.r = \x; auto w := t.m; w += s; }
sub s_object_plus(Target t, It i) { t += {"l": i, "n": (4,)}; }
sub s_object_plus_object(Target t, It i) { t += new Source(i); }
sub s_object_plus_nested(Target t, It i) { t += {"si": (8, 9), "n": (4,), "ll": ((5,), i)}; }
sub s_object_plus_many(Target t, It i) { t += {"n": (4,), "hh": {"a": many(i)}}; }
sub s_object_plus_decl(Target t, It i) { t += {"n": (4,), "dh": {"a": {"l": i}}}; }
sub s_object_plus_auto(Target t, It i) { t += {"a": i, "l": i}; }
sub s_object_plus_wide(Target t, It i) {
    t += {"n": (4,), "si": (8,), "nl": ((5,),), "nh": {}, "hl": {}, "hh": {}, "lh": (), "nlh": (), "ll": ((5,), i)};
}
sub s_object_plus_nested_object(Target t, It i) { t += new NestedSource(i); }
sub s_object_plus_union(Target t, It i) { t += {"n": (4,), "ull": ((5,), i)}; }
sub s_object_plus_typed(Target t, It i) { hash<string, It> h = {"a": i}; t += {"n": (4,), "h": h}; }
sub s_object_plus_weak_list(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.ll := l; t += h; }
sub s_object_plus_weak_hash(Target t, It i) { hash<auto> g = {"a": i}; hash<auto> h = {}; h.h := g; t += h; }
# the look at a value without its type ends at eight entries, and at sixteen in the containers in it
sub s_object_plus_eight(Target t, It i) { t += {"n": (4,), "ll": (map (4,), xrange(7)) + (i,)}; }
sub s_object_plus_nine(Target t, It i) { t += {"n": (4,), "ll": (map (4,), xrange(8)) + (i,)}; }
sub s_object_plus_inner16(Target t, It i) { t += {"hh": {"a": (map {"k" + $1: ()}, xrange(15)) + {"a": i}}}; }
sub s_object_plus_inner17(Target t, It i) { t += {"hh": {"a": (map {"k" + $1: ()}, xrange(16)) + {"a": i}}}; }
sub s_object_plus_opaque_list(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.ll @= l; t += h; }
sub s_nested_object_plus(Target t, It i) { t.a.o = t; t.a.o += {"l": i}; remove t.a.o; }
# a hash without the hashdecl is converted in a list that is assigned
sub s_list_of_decl(Target t, It i) { t.ld = ({"l": i},); }
sub s_hash_of_decls(Target t, It i) { t.hd = {"a": ({"l": (4,)}, {"l": i})}; }
sub s_data_plus(Target t, It i) { t.data += {"data": (i, {"a": 1}), "l": (1, 2, 3), "ll": ((4,), i)}; }
sub s_node(Target t, It i) { t.node.kids = ({"kids": new Hashes(i, <Node>{})},); }
sub s_node_plus(Target t, It i) { t.node_plus += {"kids": ({"kids": new Hashes(i, <NodePlus>{})},)}; }
sub s_node_list(Target t, It i) { t.node_list = ({"kids": new Hashes(i, <NodeList>{})},); }
sub s_node_union(Target t, It i) { t.node_union.kids = ({"kids": new Hashes(i, <NodeUnion>{})},); }
sub s_node_parent(Target t, It i) { t.node_parent.kids = ({"kids": new Hashes(i, <NodeChild>{})},); }
sub s_list_assignment(Target t, It i) { (t.l, t.n) = (i, (4,)); }
sub s_weak(Target t, It i) { auto w := t; w.l = i; }
sub s_weak_hash(Target t, It i) { auto w := t.h; w.a = i; }
sub s_weak_push(Target t, It i) { auto w := t.ll; push w, i; }
sub s_weak_plus(Target t, It i) { auto w := t.h; w += {"a": i}; }
# a hash with a weak reference to a list that the function holds
sub s_of_weak_list(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a := l; t.hl = h; }
sub s_of_weak_list_plus(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a := l; t.hl += h; }
sub s_of_weak_list_union(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a := l; t.hu += h; }
sub s_of_weak_list_object(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a := l; t += {"hl": h}; }
# a hash with a weak reference to a hash that the function holds
sub s_of_weak_hash(Target t, It i) { hash<auto> g = {"b": i}; hash<auto> h = {}; h.a := g; t.hh = h; }
sub s_of_weak_hash_plus(Target t, It i) { hash<auto> g = {"b": i}; hash<auto> h = {}; h.a := g; t.hh += h; }
sub s_of_weak_hash_union(Target t, It i) { hash<auto> g = {"b": i}; hash<auto> h = {}; h.a := g; t.hw += h; }
sub s_of_weak_hash_object(Target t, It i) { hash<auto> g = {"b": i}; hash<auto> h = {}; h.a := g; t += {"hh": h}; }
# hashes and lists with more levels or entries than a quick look at a value reads
#! gives a hash with no type of its values: a literal that is assigned directly takes the type of the target, and reads
#! the iterator before the store
hash<auto> sub untyped(hash<auto> h) { return h; }
sub s_deep(Target t, It i) { t.h6 = untyped({"a": {"b": {"c": {"d": {"e": {"f": i}}}}}}); }
sub s_deep_plus(Target t, It i) { t.h6 += {"a": {"b": {"c": {"d": {"e": {"f": i}}}}}}; }
hash<auto> sub many(It i) { return (map {"k" + $1: (4,)}, xrange(600)) + {"a": i}; }
sub s_many(Target t, It i) { t.h = many(i); }
sub s_many_plus(Target t, It i) { t.h += many(i); }
sub s_many_elements(Target t, It i) { t.ll = (map (4,), xrange(600)) + (i,); }
# a list and a hash with more entries than the quick look at a value reads, in another container
sub s_many_nested(Target t, It i) { t.hl = untyped({"a": (map (4,), xrange(600)) + (i,)}); }
sub s_many_nested_plus(Target t, It i) { t.hl += {"a": (map (4,), xrange(600)) + (i,)}; }
sub s_many_nested_keys(Target t, It i) { t.hh = untyped({"a": many(i)}); }
sub s_many_nested_keys_plus(Target t, It i) { t.hh += {"a": many(i)}; }
sub s_many_union(Target t, It i) { t.ull = (map (4,), xrange(600)) + (i,); }
sub s_new_push(Target t, It i) { push t.nuh.a, i; }
sub s_new_unshift(Target t, It i) { unshift t.nuh.a, i; }
sub s_new_plus(Target t, It i) { t.nuh.a += (i,); }
sub s_new_push_list(Target t, It i) { push t.nul[0], i; }
sub s_softlist(Target t, It i) { t.sl = (4, i); }
sub s_softlist_push(Target t, It i) { push t.sl, i; }
sub s_decl_in_hash(Target t, It i) { t.dh = {"a": {"l": i}}; }
sub s_decl_in_hash_plus(Target t, It i) { t.dh += {"a": {"l": i}}; }
sub s_splice_nested(Target t, It i) { t.lh = ({"b": (4,)}, {"b": (5,)}); splice t.lh, 1, 1, {"a": i}; }
sub s_extract_nested(Target t, It i) { t.lh = ({"b": (4,)}, {"b": (5,)}); t.a = extract t.lh, 1, 1, {"a": i}; }
# an opaque reference to a list that has the iterator
sub s_of_opaque_list(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a @= l; t.hl = h; }
sub s_of_opaque_list_plus(Target t, It i) { list<auto> l = (i,); hash<auto> h = {}; h.a @= l; t.hl += h; }
sub s_of_opaque_hash_plus(Target t, It i) { hash<auto> g = {"b": i}; hash<auto> h = {}; h.a @= g; t.hh += h; }
sub s_global(Target t, It i) { gl = i; }
sub s_global_hash(Target t, It i) { gh.a = i; }
sub by_reference(reference<list<int>> r, It i) { r = i; }
sub s_reference(Target t, It i) { by_reference(\t.l, i); }
sub s_foreach(Target t, It i) { foreach gl in ((i,)) { check("loop variable", L, gl); } }

# the function, the code that reads what it writes, and the value expected
const Forms = {
    "member": (\s_member(), auto sub (Target t) { return t.l; }, L),
    "or-nothing member": (\s_or_nothing(), auto sub (Target t) { return t.n; }, L),
    "list<softint>": (\s_softint(), auto sub (Target t) { return t.si; }, L),
    "static variable": (\s_static(), auto sub (Target t) { return Target::s; }, L),
    "hash element": (\s_hash_member(), auto sub (Target t) { return t.h; }, {"a": L}),
    "hash element, key": (\s_hash_key(), auto sub (Target t) { return t.h; }, {"a": L}),
    "hash": (\s_hash(), auto sub (Target t) { return t.h; }, {"a": L, "b": (4,)}),
    "element of a nested hash": (\s_hash_hash(), auto sub (Target t) { return t.hh; }, {"a": {"b": L}}),
    "hashdecl member": (\s_decl_member(), auto sub (Target t) { return t.d.l; }, L),
    "list element": (\s_element(), auto sub (Target t) { return t.ll; }, (L,)),
    "list": (\s_list(), auto sub (Target t) { return t.ll; }, ((4,), L)),
    "push": (\s_push(), auto sub (Target t) { return t.ll; }, (L,)),
    "push, no value": (\s_push_nothing(), auto sub (Target t) { return t.nl; }, (L,)),
    "push of a hash": (\s_push_nested(), auto sub (Target t) { return t.lh; }, ({"a": L},)),
    "push of a hash, no value": (\s_push_nested_nothing(), auto sub (Target t) { return t.nlh; }, ({"a": L},)),
    "push, union with no value": (\s_push_union(), auto sub (Target t) { return t.ul; }, (L,)),
    "push, union with int and no value": (\s_push_union_int(), auto sub (Target t) { return t.ui; }, (L,)),
    "push, union with string and no value": (\s_push_union_string(), auto sub (Target t) { return t.us; }, (L,)),
    "push of a hash, union with no value": (\s_push_union_hash(), auto sub (Target t) { return t.uh; }, ({"a": L},)),
    "unshift, union with no value": (\s_unshift_union(), auto sub (Target t) { return t.ul; }, (L,)),
    "unshift": (\s_unshift(), auto sub (Target t) { return t.ll; }, (L,)),
    "unshift, no value": (\s_unshift_nothing(), auto sub (Target t) { return t.nl; }, (L,)),
    "splice": (\s_splice(), auto sub (Target t) { return t.ll; }, ((4,), L, (6,))),
    "splice, one value": (\s_splice_one(), auto sub (Target t) { return t.ll; }, (L,)),
    "extract": (\s_extract(), auto sub (Target t) { return t.ll; }, ((4,), L, (6,))),
    "list += value": (\s_plus(), auto sub (Target t) { return t.ll; }, (L,)),
    "list += list": (\s_plus_list(), auto sub (Target t) { return t.ll; }, (L, (4,))),
    "list += list, no value": (\s_plus_nothing(), auto sub (Target t) { return t.nl; }, (L, (4,))),
    "list += hash": (\s_plus_nested(), auto sub (Target t) { return t.lh; }, ({"a": L},)),
    "list += hash, no value": (\s_plus_nested_nothing(), auto sub (Target t) { return t.nlh; }, ({"a": L},)),
    "element that can be any hash": (\s_union(), auto sub (Target t) { return t.hx; }, {"a": L}),
    "+= to elements that can be any hash": (\s_union_plus(), auto sub (Target t) { return t.hx; },
        {"a": L, "b": {"c": 1}}),
    "hash += hash": (\s_hash_plus(), auto sub (Target t) { return t.h; }, {"a": L, "b": (4,)}),
    "hash += hash, no value": (\s_hash_plus_nothing(), auto sub (Target t) { return t.nh; }, {"a": L}),
    "hash += object": (\s_hash_plus_object(), auto sub (Target t) { return t.h; }, {"l": L}),
    "hashdecl += hash": (\s_decl_plus(), auto sub (Target t) { return (t.d.l, t.d.i); }, (L, 5)),
    "hashdecl with a parent += hash": (\s_child_plus(), auto sub (Target t) { return (t.c.l, t.c.k); }, (L, 5)),
    "hashdecl += hash with a reference": (\s_mixed_plus(), auto sub (Target t) { return t.m.l; }, L),
    "hashdecl += object with a reference": (\s_mixed_plus_object(), auto sub (Target t) { return t.m.l; }, L),
    "weak: hashdecl += object with a reference": (\s_weak_mixed_plus_object(),
        auto sub (Target t) { return t.m.l; }, L),
    "object += hash": (\s_object_plus(), auto sub (Target t) { return (t.l, t.n); }, (L, (4,))),
    "object += object": (\s_object_plus_object(), auto sub (Target t) { return t.l; }, L),
    "object += hash, an iterator in the last list": (\s_object_plus_nested(),
        auto sub (Target t) { return (t.si, t.n, t.ll); }, ((8, 9), (4,), ((5,), L))),
    "object += hash, many keys of a nested hash": (\s_object_plus_many(),
        auto sub (Target t) { return (t.n, t.hh.a.a, elements t.hh.a); }, ((4,), L, 601)),
    "object += hash, a hashdecl in a hash": (\s_object_plus_decl(),
        auto sub (Target t) { return (t.n, t.dh.a.l); }, ((4,), L)),
    "object += hash, a member of any type keeps the iterator": (\s_object_plus_auto(),
        auto sub (Target t) { return (t.a instanceof It, t.l); }, (True, L)),
    "object += hash, an iterator in the last of many members": (\s_object_plus_wide(),
        auto sub (Target t) { return (t.n, t.ll); }, ((4,), ((5,), L))),
    "object += object, an iterator in a list": (\s_object_plus_nested_object(),
        auto sub (Target t) { return (t.a instanceof It, t.ll); }, (True, ((5,), L))),
    "object += hash, a member of a union type": (\s_object_plus_union(),
        auto sub (Target t) { return (t.n, t.ull); }, ((4,), ((5,), L))),
    "object += hash, an iterator in a typed hash": (\s_object_plus_typed(),
        auto sub (Target t) { return (t.n, t.h); }, ((4,), {"a": L})),
    "object += hash, a member is a weak list": (\s_object_plus_weak_list(), auto sub (Target t) { return t.ll; },
        (L,)),
    "object += hash, a member is a weak hash": (\s_object_plus_weak_hash(), auto sub (Target t) { return t.h; },
        {"a": L}),
    "object += hash, a member is an opaque list": (\s_object_plus_opaque_list(),
        auto sub (Target t) { return t.ll; }, (L,)),
    "object += hash, an iterator in the eighth entry of a list": (\s_object_plus_eight(),
        auto sub (Target t) { return (t.n, t.ll.size(), t.ll.last()); }, ((4,), 8, L)),
    "object += hash, an iterator in the ninth entry of a list": (\s_object_plus_nine(),
        auto sub (Target t) { return (t.n, t.ll.size(), t.ll.last()); }, ((4,), 9, L)),
    "object += hash, an iterator in the sixteenth nested entry": (\s_object_plus_inner16(),
        auto sub (Target t) { return (t.hh.a.a, elements t.hh.a); }, (L, 16)),
    "object += hash, an iterator in the seventeenth nested entry": (\s_object_plus_inner17(),
        auto sub (Target t) { return (t.hh.a.a, elements t.hh.a); }, (L, 17)),
    "object of a member += hash": (\s_nested_object_plus(), auto sub (Target t) { return t.l; }, L),
    "list of a hashdecl": (\s_list_of_decl(), auto sub (Target t) { return t.ld[0].l; }, L),
    "hash of lists of a hashdecl": (\s_hash_of_decls(), auto sub (Target t) { return map $1.l, t.hd.a; }, ((4,), L)),
    "hashdecl with untyped data += hash": (\s_data_plus(), auto sub (Target t) { return (t.data.l, t.data.ll); },
        (L, ((4,), L))),
    "hashdecl that refers to itself": (\s_node(), auto sub (Target t) { return t.node.kids[0].kids.size(); }, 3),
    "hashdecl that refers to itself += hash": (\s_node_plus(),
        auto sub (Target t) { return t.node_plus.kids[0].kids.size(); }, 3),
    "list of a hashdecl that refers to itself": (\s_node_list(),
        auto sub (Target t) { return t.node_list[0].kids.size(); }, 3),
    "hashdecl that refers to itself in a union": (\s_node_union(),
        auto sub (Target t) { return t.node_union.kids[0].kids.size(); }, 3),
    "hashdecl that refers to a hashdecl with it as the parent": (\s_node_parent(),
        auto sub (Target t) { return t.node_parent.kids[0].kids.size(); }, 3),
    "list assignment": (\s_list_assignment(), auto sub (Target t) { return (t.l, t.n); }, (L, (4,))),
    "weak: member": (\s_weak(), auto sub (Target t) { return t.l; }, L),
    "weak: hash element": (\s_weak_hash(), auto sub (Target t) { return t.h; }, {"a": L}),
    "weak: push": (\s_weak_push(), auto sub (Target t) { return t.ll; }, (L,)),
    "weak: hash += hash": (\s_weak_plus(), auto sub (Target t) { return t.h; }, {"a": L}),
    "hash that holds a weak list": (\s_of_weak_list(), auto sub (Target t) { return t.hl; }, {"a": (L,)}),
    "hash += hash that holds a weak list": (\s_of_weak_list_plus(), auto sub (Target t) { return t.hl; }, {"a": (L,)}),
    "hash += hash that holds a weak list, with a reference type": (\s_of_weak_list_union(),
        auto sub (Target t) { return t.hu; }, {"a": (L,)}),
    "object += hash that holds a weak list": (\s_of_weak_list_object(), auto sub (Target t) { return t.hl; },
        {"a": (L,)}),
    "hash that holds a weak hash": (\s_of_weak_hash(), auto sub (Target t) { return t.hh; }, {"a": {"b": L}}),
    "hash += hash that holds a weak hash": (\s_of_weak_hash_plus(), auto sub (Target t) { return t.hh; },
        {"a": {"b": L}}),
    "hash += hash that holds a weak hash, with a reference type": (\s_of_weak_hash_union(),
        auto sub (Target t) { return t.hw; }, {"a": {"b": L}}),
    "object += hash that holds a weak hash": (\s_of_weak_hash_object(), auto sub (Target t) { return t.hh; },
        {"a": {"b": L}}),
    "six levels": (\s_deep(), auto sub (Target t) { return t.h6; }, {"a": {"b": {"c": {"d": {"e": {"f": L}}}}}}),
    "six levels +=": (\s_deep_plus(), auto sub (Target t) { return t.h6; },
        {"a": {"b": {"c": {"d": {"e": {"f": L}}}}}}),
    "many keys": (\s_many(), auto sub (Target t) { return (t.h.a, t.h.size()); }, (L, 601)),
    "many keys +=": (\s_many_plus(), auto sub (Target t) { return (t.h.a, t.h.size()); }, (L, 601)),
    "many elements": (\s_many_elements(), auto sub (Target t) { return (t.ll.last(), t.ll.size()); }, (L, 601)),
    "many elements of a nested list": (\s_many_nested(),
        auto sub (Target t) { return (t.hl.a[600], t.hl.a.lsize()); }, (L, 601)),
    "many elements of a nested list +=": (\s_many_nested_plus(),
        auto sub (Target t) { return (t.hl.a[600], t.hl.a.lsize()); }, (L, 601)),
    "many keys of a nested hash": (\s_many_nested_keys(),
        auto sub (Target t) { return (t.hh.a.a, elements t.hh.a); }, (L, 601)),
    "many keys of a nested hash +=": (\s_many_nested_keys_plus(),
        auto sub (Target t) { return (t.hh.a.a, elements t.hh.a); }, (L, 601)),
    "many elements, union of lists": (\s_many_union(),
        auto sub (Target t) { return (t.ull[600], t.ull.lsize()); }, (L, 601)),
    "push, new hash of a union": (\s_new_push(), auto sub (Target t) { return t.nuh; }, {"a": (L,)}),
    "unshift, new hash of a union": (\s_new_unshift(), auto sub (Target t) { return t.nuh; }, {"a": (L,)}),
    "+=, new hash of a union": (\s_new_plus(), auto sub (Target t) { return t.nuh; }, {"a": (L,)}),
    "push, new list of a union": (\s_new_push_list(), auto sub (Target t) { return t.nul; }, ((L,),)),
    "hash of a hashdecl": (\s_decl_in_hash(), auto sub (Target t) { return t.dh.a.l; }, L),
    "splice of a hash": (\s_splice_nested(), auto sub (Target t) { return t.lh; }, ({"b": (4,)}, {"a": L})),
    "extract of a hash": (\s_extract_nested(), auto sub (Target t) { return t.lh; }, ({"b": (4,)}, {"a": L})),
    "hash that holds an opaque list": (\s_of_opaque_list(), auto sub (Target t) { return t.hl; }, {"a": (L,)}),
    "hash += hash that holds an opaque list": (\s_of_opaque_list_plus(), auto sub (Target t) { return t.hl; },
        {"a": (L,)}),
    "hash += hash that holds an opaque hash": (\s_of_opaque_hash_plus(), auto sub (Target t) { return t.hh; },
        {"a": {"b": L}}),
    "global variable": (\s_global(), auto sub (Target t) { return gl; }, L),
    "element of a global variable": (\s_global_hash(), auto sub (Target t) { return gh; }, {"a": L}),
    "reference": (\s_reference(), auto sub (Target t) { return t.l; }, L),
    "loop variable": (\s_foreach(), auto sub (Target t) { return gl; }, L),
};

sub reset() {
    gl = ();
    gh = {};
    Target::s = ();
}

#! calls the form and returns the error, if any
string sub call(code form, Target t, It i) {
    try {
        form(t, i);
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! returns the description of the exception that the code raises
string sub description(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.desc;
    }
    return "no exception";
}

#! returns the value without its type at parse time
auto sub to_auto(auto v) {
    return v;
}

# += with values of which some are refused, into local variables, which no closure captures: no lock is held
hash<auto> sub refused_hash_plus(auto v) {
    hash<string, list<int>> h = {};
    try {
        h += v;
    } catch (hash<ExceptionInfo> ex) {
        return {"desc": ex.desc, "value": h};
    }
    return {"value": h};
}
hash<auto> sub refused_decl_plus(auto v) {
    hash<Decl> h();
    try {
        h += v;
    } catch (hash<ExceptionInfo> ex) {
        return {"desc": ex.desc, "value": h.l};
    }
    return {"value": h.l};
}
hash<auto> sub refused_list_plus(auto v) {
    list<list<int>> l = ();
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return {"desc": ex.desc, "value": l};
    }
    return {"value": l};
}

# stores of a wrong value into local variables, which no closure captures: no lock is held
sub bad_list() { list<int> l = (); l = new Bad(); }
sub bad_push() { list<list<int>> l = (); push l, new Bad(); }
sub bad_plus() { list<list<int>> l = (); l += (new Bad(),); }
sub bad_hash_plus() { hash<string, list<int>> h = {}; h += {"a": new Bad()}; }
sub bad_nested() { hash<string, hash<string, list<int>>> h = {}; h = {"a": {"b": new Bad()}}; }
sub bad_push_nested() { list<hash<string, list<int>>> l = (); push l, {"a": new Bad()}; }
sub bad_decl() { hash<Decl> d(); d.l = new Bad(); }
sub bad_decl_plus() { hash<Decl> d(); d += {"l": new Bad()}; }

#! a variable that a closure captures
sub captured() {
    list<int> x = (9,);
    list<int> seen = ();
    code read = sub () { seen = x; };
    code write = sub (It i) { x = i; };
    It i(sub () { check("captured variable: read in a thread", "ok", in_thread(read)); });
    write(i);
    check("captured variable: value read", (9,), seen);
    check("captured variable", L, x);
    x = new It(sub () { read(); });
    check("captured variable, stored by its owner", L, x);
}

sub local_variable() {
    list<int> x = new It();
    check("local variable", L, x);
    list<list<int>> y = ();
    push y, new It();
    y += (new It(), (4,));
    check("local variable, container", (L, L, (4,)), y);
}

#! += of n iterators to a hash whose hashdecl is replaced by each of them with one that reads the next one
/** returns the error, if any, and the number of members that have a value afterwards
*/
list<auto> sub type_changes(int n) {
    string src = "
class It inherits AbstractIterator {
    public { int i = 0; code on_next; }
    constructor(code on_next) { self.on_next = on_next; }
    bool next() { on_next(); return ++i <= 3; }
    auto getValue() { return i; }
    bool valid() { return i > 0 && i <= 3; }
}
class Target { public { auto a; } }
";
    for (int i = 0; i < n; ++i) {
        src += sprintf("hashdecl D%d {", i)
            + foldl $1 + $2, (map sprintf(" %s m%d;", $1 == i ? "*list<int>" : "auto", $1), xrange(n)) + " }\n";
    }
    src += "list<code> sub get_types() { return ("
        + foldl $1 + $2, (map sprintf("auto sub () { return <D%d>{}; }, ", $1), xrange(n)) + "); }
list<auto> sub run(int n) {
    list<code> types = get_types();
    Target t();
    t.a = types[0]();
    hash<auto> h = {};
    foreach int i in (xrange(n)) {
        int next_type = i + 1;
        h{'m' + i} = new It(sub () { if (next_type < n) { t.a = types[next_type](); } });
    }
    string err = 'ok';
    try {
        t.a += h;
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return (err, (map 1, t.a.iterator(), exists $1).size());
}
";
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS);
    p.parse(src, "types");
    return p.callFunction("run", n);
}

sub locks() {
    foreach hash<auto> f in (Forms.pairIterator()) {
        code form = f.value[0];
        code read = f.value[1];
        auto expected = f.value[2];

        # the methods read what is written, in this thread and in another one that they wait for
        reset();
        Target t();
        string result = "";
        It i(sub () { read(t); result = in_thread(sub () { read(t); }); });
        check(f.key, "ok", call(form, t, i));
        check(f.key + ": read in a thread", "ok", result);
        check(f.key + ": value", expected, read(t));
        if (f.key == "extract") {
            check("extract: the elements removed", ((5,),), t.a);
        }
        check(f.key + ": the iterator is read once", 4, i.calls);

        # an iterator that raises an exception leaves the value as it was, with no lock held
        reset();
        t = new Target();
        i = new It(sub () { if (i.calls == 3) { throw "HALF-WAY"; } });
        check(f.key + ": exception", "HALF-WAY", call(form, t, i));
        check(f.key + ": no part of it is stored", False, sprintf("%y", read(t)) =~ /1/);
        check(f.key + ": no lock is held", "ok", in_thread(sub () { t.l = (7,); gl = (7,); }));

        # an iterator that writes the same target: the store made last wins, and is made once
        reset();
        t = new Target();
        bool inner = False;
        i = new It(sub () {
            if (!inner) {
                inner = True;
                call(form, t, new It());
            }
        });
        check(f.key + ": stores into its own target", "ok", call(form, t, i));
        check(f.key + ": is read once then", 4, i.calls);
    }

    # a weak list that its member refuses: the error is raised before any other member is stored
    {
        Target t();
        list<auto> l = ("x",);
        hash<auto> h = {};
        h.n = (4,);
        h.ll := l;
        check("object += hash, a weak list that is refused", "RUNTIME-TYPE-ERROR",
            call(sub (Target t0, It i) { t0 += h; }, t, new It()));
        check("object += hash, a weak list that is refused: nothing is stored", NOTHING, t.n);
    }

    # an iterator is not taken for an element of a softlist type, nor a hash for a hashdecl with +=: the store is
    # refused, changes nothing, and holds no lock
    foreach hash<auto> f in ({
        "softlists": (\s_softlist(), auto sub (Target t) { return t.sl; }, ()),
        "push, softlists": (\s_softlist_push(), auto sub (Target t) { return t.sl; }, ()),
        "hash of a hashdecl +=": (\s_decl_in_hash_plus(), auto sub (Target t) { return t.dh; }, {}),
    }.pairIterator()) {
        code form = f.value[0];
        code read = f.value[1];
        reset();
        Target t();
        It i();
        check(f.key + ": refused", "RUNTIME-TYPE-ERROR", call(form, t, i));
        check(f.key + ": unchanged", f.value[2], read(t));
        check(f.key + ": the iterator is not read", 0, i.calls);
        check(f.key + ": no lock is held", "ok", in_thread(sub () { t.l = (7,); }));
    }

    # an iterator that raises an exception leaves no container that the store would have made
    foreach string k in (("push, new hash of a union", "unshift, new hash of a union", "+=, new hash of a union",
        "push, new list of a union")) {
        Target t();
        check(k + ": exception", "HALF-WAY", call(Forms{k}[0], t, new It(sub () { throw "HALF-WAY"; })));
        check(k + ": no container is left", NOTHING, t.nuh ?? t.nul);
    }

    # an iterator that deletes the object written
    foreach string k in (("member", "hash element", "list element", "push", "list += list", "hash += hash",
        "object += hash", "weak: member")) {
        reset();
        Target t();
        It i(sub () { delete t; });
        check(k + ": the object is deleted", "OBJECT-ALREADY-DELETED", call(Forms{k}[0], t, i));
    }

    # an iterator that changes what is written
    {
        Target t();
        t.ll = ((8,),);
        It i(sub () { push t.ll, (7,); });
        s_push(t, i);
        check("push: other values are pushed meanwhile", ((8,), (7,), (7,), (7,), (7,), L), t.ll);
        t.ll = ((8,),);
        i = new It(sub () { splice t.ll, 0, 1; });
        s_plus_list(t, i);
        check("+=: the list is emptied meanwhile", (L, (4,)), t.ll);
        t.h = {"a": (8,)};
        i = new It(sub () { t.h = {"c": (9,)}; });
        s_hash_plus(t, i);
        check("+=: the hash is replaced meanwhile", {"c": (9,), "a": L, "b": (4,)}, t.h);
    }

    # an iterator that writes its own target each time that it is asked for a value: the store is made once, last
    {
        Target t();
        It i(sub () { t.l = (9,); });
        check("a store for each value", "ok", call(\s_member(), t, i));
        check("a store for each value: value", L, t.l);
        check("a store for each value: read once", 4, i.calls);
        i = new It(sub () { t.h = {"a": new It()}; });
        check("a store of an iterator for each value", "ok", call(\s_hash_member(), t, i));
        check("a store of an iterator for each value: value", {"a": L}, t.h);
        check("a store of an iterator for each value: read once", 4, i.calls);
    }

    # an iterator that puts a container of another type in the place of the one written: the values read are checked
    # for the new one, and the store is not made again and again
    {
        Target t();
        hash<string, list<int>> ints = {};
        hash<string, list<string>> strings = {"x": ("y",)};
        t.a = ints;
        It i(sub () { t.a = strings; });
        check("another type", "RUNTIME-TYPE-ERROR", call(sub (Target t, It i) { t.a.k = i; }, t, i));
        check("another type: value", {"x": ("y",)}, t.a);
        check("another type: read once", 4, i.calls);
        t.a = ints;
        i = new It(sub () { t.a = strings; });
        check("another type, +=", "RUNTIME-TYPE-ERROR", call(sub (Target t, It i) { t.a += {"k": i}; }, t, i));
        check("another type, +=: value", {"x": ("y",)}, t.a);
        check("another type, +=: read once", 4, i.calls);
        # an object is added to a list as it is, and its members to a hash
        t.a = ints;
        i = new It(sub () { t.a = (7, "x"); });
        Source source(i);
        check("a list, += object", "ok", call(sub (Target t, It i) { t.a += source; }, t, i));
        check("a list, += object: number of elements", 3, t.a.size());
        check("a list, += object: element", True, t.a[2] === source);
        # the object whose member is written, and an object as the new target
        Own own();
        own.a = ints;
        own.l = new It(sub () { own.a = (7, "x"); });
        check("a list, += the object that holds it", "ok", call(sub (Target t, It i) { own.a += own; }, t, i));
        check("a list, += the object that holds it: number of elements", 3, own.a.size());
        check("a list, += the object that holds it: element", True, own.a[2] === own);
        remove own.a;
        Target other();
        t.a = ints;
        i = new It(sub () { t.a = other; });
        source.l = i;
        check("an object, += object", "ok", call(sub (Target t, It i) { t.a += source; }, t, i));
        check("an object, += object: value", L, other.l);
        check("an object, += object: read once", 4, i.calls);
        # the members were converted for the hash, and the object is for the list: each iterator is read once
        t.a = ints;
        i = new It(sub () { t.a = new list<list<int>>(); });
        MemberIterator mi(i);
        check("a list of lists, += iterator", "ok", call(sub (Target t, It i) { t.a += mi; }, t, i));
        check("a list of lists, += iterator: value", ((10, 20, 30),), t.a);
        check("a list of lists, += iterator: the member is read once", 4, i.calls);
        check("a list of lists, += iterator: the iterator is read once", 4, MemberIterator::calls);
        # the other way round: the iterator was read for the list, and the members are for the hash
        t.a = new list<list<int>>();
        mi = new MemberIterator((4, 5));
        MemberIterator::on_next = sub () { t.a = ints; };
        check("a hash, += iterator", "ok", call(sub (Target t, It i) { t.a += mi; }, t, i));
        check("a hash, += iterator: value", {"l": (4, 5)}, t.a);
        remove MemberIterator::on_next;
    }

    # iterators that each change the type of the target to one that reads another of them: the store ends
    {
        check("16 changes of the type", ("ok", 16), type_changes(16));
        check("17 changes of the type", ("REFERENCE-BIND-ERROR", 0), type_changes(17));
    }

    # only the parts of a value whose types can read an iterator are looked at: a value that holds the same list many
    # times over would never be done with otherwise
    {
        Target t();
        auto x = (1,);
        for (int i = 0; i < 50; ++i) {
            x = (x, x);
        }
        t.m += {"data": x};
        check("shared lists, hashdecl +=", 2, t.m.data.size());
        hash<string, list<auto>> h = {};
        t.a = h;
        t.a.k = x;
        check("shared lists, hash element", 2, t.a.k.size());
        t.a += {"m": x};
        check("shared lists, hash +=", 2, t.a.m.size());
        # a type that refers to itself does not convert the hashes that such a hash holds
        auto y = {"c": 1};
        for (int i = 0; i < 50; ++i) {
            y = {"a": y, "b": y};
        }
        t.tree.a = y;
        check("shared hashes, hashdecl member", ("a", "b"), keys t.tree.a);
        t.tree += y;
        check("shared hashes, hashdecl +=", ("a", "b"), keys t.tree.b);
        # a hash without the hashdecl is refused as the value of a hashdecl member: its members are not looked at
        y = {"l": (1,)};
        for (int i = 0; i < 50; ++i) {
            y = {"a": y, "b": y};
        }
        check("shared hashes, list of a hashdecl", "RUNTIME-TYPE-ERROR",
            call(sub (Target t, It i) { t.ls = (y,); }, t, new It()));
        check("shared hashes, push", "RUNTIME-TYPE-ERROR", call(sub (Target t, It i) { push t.ls, y; }, t, new It()));
        check("shared hashes, member +=", "RUNTIME-TYPE-ERROR",
            call(sub (Target t, It i) { t.shared += {"a": y}; }, t, new It()));
        check("shared hashes refused: the values stay", ((), NOTHING), (t.ls, t.shared.a));
        It i();
        t.tree.a = {"l": i};
        auto kept = t.tree.a;
        check("an iterator in a hash without the hashdecl is kept", True, kept.l instanceof It);
        t.m += {"data": i, "l": i};
        check("an iterator that the type keeps", True, t.m.data instanceof It);
        check("an iterator that the type keeps, and one read", L, t.m.l);
    }

    # an iterator that gives a value of the wrong type
    {
        Target t();
        t.l = (5,);
        check("wrong type", "RUNTIME-TYPE-ERROR", call(\s_member(), t, new Bad()));
        check("wrong type: the value stays", (5,), t.l);
        check("wrong type, push", "RUNTIME-TYPE-ERROR", call(\s_push(), t, new Bad()));
        check("wrong type, push: the value stays", (), t.ll);
        # the description is that of the same store into a local variable, which has no lock
        check("description", description(\bad_list()), description(sub () { t.l = new Bad(); }));
        check("description, push", description(\bad_push()), description(sub () { push t.ll, new Bad(); }));
        check("description, list +=", description(\bad_plus()), description(sub () { t.ll += (new Bad(),); }));
        check("description, hash +=", description(\bad_hash_plus()),
            description(sub () { t.h += {"a": new Bad()}; }));
        check("description, nested hash", description(\bad_nested()),
            description(sub () { t.hh = {"a": {"b": new Bad()}}; }));
        check("description, push of a hash", description(\bad_push_nested()),
            description(sub () { push t.lh, {"a": new Bad()}; }));
        check("wrong type in a nested hash: nothing is stored", {}, t.hh);
        check("wrong type in a hash that is pushed: nothing is stored", (), t.lh);
        string desc = description(sub () { t.d.l = new Bad(); });
        check("description, hashdecl member", description(\bad_decl()), desc);
        check("description, name of the hashdecl", True, desc =~ /while assigning to hashdecl 'Decl'/);
        check("description, hashdecl +=", description(\bad_decl_plus()),
            description(sub () { t.d += {"l": new Bad()}; }));
    }

    # a weak reference would be to a list that nothing holds
    {
        Target t();
        It i();
        string err;
        try {
            t.l := i;
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        check("weak assignment", "RUNTIME-TYPE-ERROR", err);
        check("weak assignment: the iterator is not read", 0, i.calls);
        # the conversion of a container that holds the iterator makes a copy that nothing else holds
        hash<auto> h = {"a": i};
        list<auto> l = (new It(),);
        check("weak assignment of a hash", True, description(sub () { t.h := h; }) =~ /weak assignment operator/);
        check("weak assignment of a hash: nothing is stored", {}, t.h);
        check("weak assignment of a list", True, description(sub () { t.ll := l; }) =~ /weak assignment operator/);
        check("weak assignment of a list: nothing is stored", (), t.ll);
    }

    # a type with an alternative that keeps the value converts nothing, so the weak assignment is made
    {
        Keeper k();
        It i();
        check("weak assignment of an iterator that the type keeps", "no exception",
            description(sub () { k.u := i; }));
        check("weak assignment of an iterator that the type keeps: the value", True, k.u instanceof It);
        list<It> li = (i,);
        check("weak assignment of a list that the type keeps", "no exception", description(sub () { k.ul := li; }));
        check("weak assignment of a list that the type keeps: the value", True, k.ul[0] instanceof It);
        check("opaque assignment of an iterator that the type keeps", "no exception",
            description(sub () { k.u @= i; }));
        check("opaque assignment of an iterator that the type keeps: the value", True, k.u instanceof It);
        check("weak and opaque assignments: the iterator is not read", 0, i.calls);
    }

    # the reference that the store holds to its operand is released after its locks: the release of an object in a cycle
    # takes the lock of the object, for which another thread can wait that holds it and waits for this one
    {
        hash<string, code> stores = {
            "an iterator": nothing sub (list<Peer> l) { l[0].l = l[1]; },
            "an iterator in a list": nothing sub (list<Peer> l) { l[0].ll = ((1,), l[1]); },
            "an iterator that the type keeps": nothing sub (list<Peer> l) { l[0].u = l[1]; },
            "a list with an iterator that the type keeps": nothing sub (list<Peer> l) {
                list<Peer> items = (l[1],);
                l[0].ul = items;
            },
            "weak assignment": nothing sub (list<Peer> l) { l[0].u := l[1]; },
            "+= of a list": nothing sub (list<Peer> l) { l[0].ll += ((1,), l[1]); },
            "+= of a hash": nothing sub (list<Peer> l) { l[0].h += {"a": l[1]}; },
            "push": nothing sub (list<Peer> l) { push l[0].ll, l[1]; },
            # the check of the store makes the first hash, and releases it when it gets to the iterator
            "a hash with an object before an iterator": nothing sub (list<Peer> l) {
                l[0].infos = ({"peer": l[1]}, {"l": l[1]});
            },
            "a hash of hashes with an object before an iterator": nothing sub (list<Peer> l) {
                l[0].hinfos = {"a": {"peer": l[1]}, "b": {"l": l[1]}};
            },
        };
        foreach hash<auto> i in (stores.pairIterator()) {
            check("locks taken by a store, " + i.key, 0, nested_locks(i.value));
        }
    }

    # += with values that are refused, beside an iterator: the same is stored, and the same error raised, as with a
    # local variable, for which no lock is held
    {
        It i;
        hash<string, code<auto()>> values = {
            "a refused value, then an iterator": auto sub () { return {"a": "x", "b": i}; },
            "an iterator, then a refused value": auto sub () { return {"b": i, "a": "x"}; },
            "an iterator between refused values": auto sub () { return {"a": "x", "b": i, "c": "y"}; },
        };
        foreach hash<auto> v in (values.pairIterator()) {
            code<auto()> get = v.value;
            Target t();
            i = new It();
            hash<auto> local = refused_hash_plus(get());
            i = new It();
            string desc = description(sub () { t.h += get(); });
            check("hash +=, " + v.key + ": error", local.desc, desc);
            check("hash +=, " + v.key + ": local value", {"b": (1, 2, 3)}, local.value);
            check("hash +=, " + v.key + ": value", {"b": (1, 2, 3)}, t.h);
            check("hash +=, " + v.key + ": the iterator is read once", 4, i.calls);
        }
        Target t();
        hash<auto> local = refused_decl_plus({"l": new It(), "none": 1});
        check("hashdecl +=, unknown key: error", local.desc,
            description(sub () { t.d += to_auto({"l": new It(), "none": 1}); }));
        check("hashdecl +=, unknown key: value", (1, 2, 3), t.d.l);
        check("hashdecl +=, unknown key: local value", (1, 2, 3), local.value);
        # the elements before the refused one are stored
        i = new It();
        local = refused_list_plus(((4,), "x", i));
        check("list +=, a refused value, then an iterator: error", local.desc,
            description(sub () { t.ll += to_auto(((4,), "x", i)); }));
        check("list +=, a refused value, then an iterator: value", ((4,),), t.ll);
        check("list +=, a refused value, then an iterator: local value", ((4,),), local.value);
        check("list +=, a refused value, then an iterator: the iterator is not read", 0, i.calls);
    }

    captured();
    local_variable();
    chosen_alternative();
    chosen_alternative_two_levels();
    chosen_alternative_three_levels();
    container_removed();
}

#! unions whose first alternative refuses the value that is stored, but takes the value that it is converted to
typedef Refused = *union<hash<string, list<softlist<string>>>, hash<string, *list<list<int>>>>;
typedef Taken = *union<hash<string, list<softlist<int>>>, hash<string, list<list<int>>>>;
typedef ListTaken = *union<list<list<softlist<int>>>, list<list<list<int>>>>;
typedef Bound = *union<hash<string, list<list<reference<int>>>>, hash<string, list<softlist<reference<int>>>>>;

class Unions {
    public {
        Refused refused;
        Taken taken;
        ListTaken list_taken;
        Bound bound;
    }
}

our Refused global_refused;
our Taken global_taken;
our ListTaken global_list_taken;
our Bound global_bound;

#! the first value selects the alternative of a union once, also if the store is made again: as for a local variable,
#! which has no lock and whose store is made once
sub chosen_alternative() {
    int n = 1;
    Unions u();
    {
        Refused v;
        v.a = (new It(),);
        u.refused.a = (new It(),);
        global_refused.a = (new It(),);
        check("alternative that refuses the list, local variable", {"a": (L,)}, v);
        check("alternative that refuses the list, member", v, u.refused);
        check("alternative that refuses the list, member's type", v.fullType(), u.refused.fullType());
        check("alternative that refuses the list, global variable", v, global_refused);
        check("alternative that refuses the list, global variable's type", v.fullType(), global_refused.fullType());
    }
    {
        Refused v;
        remove u.refused;
        remove global_refused;
        v.a += (new It(),);
        u.refused.a += (new It(),);
        global_refused.a += (new It(),);
        check("+=, alternative that refuses the list, local variable", {"a": (L,)}, v);
        check("+=, alternative that refuses the list, member", v, u.refused);
        check("+=, alternative that refuses the list, member's type", v.fullType(), u.refused.fullType());
        check("+=, alternative that refuses the list, global variable", v, global_refused);
        check("+=, alternative that refuses the list, global variable's type", v.fullType(),
            global_refused.fullType());
    }
    {
        Taken v;
        v.a = (new It(),);
        u.taken.a = (new It(),);
        global_taken.a = (new It(),);
        check("alternative that takes the list, local variable", {"a": (L,)}, v);
        check("alternative that takes the list, member", v, u.taken);
        check("alternative that takes the list, member's type", v.fullType(), u.taken.fullType());
        check("alternative that takes the list, global variable's type", v.fullType(), global_taken.fullType());
    }
    {
        Taken v;
        remove u.taken;
        remove global_taken;
        v.a += (new It(),);
        u.taken.a += (new It(),);
        global_taken.a += (new It(),);
        check("+=, alternative that takes the list, member", v, u.taken);
        check("+=, alternative that takes the list, member's type", v.fullType(), u.taken.fullType());
        check("+=, alternative that takes the list, global variable's type", v.fullType(), global_taken.fullType());
        # the type decides what a later store does
        string err = "ok";
        try {
            push u.taken.b, 5;
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        check("+=, a later push to the member", "RUNTIME-TYPE-ERROR", err);
    }
    {
        ListTaken v;
        v[0] = (new It(),);
        u.list_taken[0] = (new It(),);
        global_list_taken[0] = (new It(),);
        check("alternative of a list, local variable", ((L,),), v);
        check("alternative of a list, member", v, u.list_taken);
        check("alternative of a list, member's type", v.fullType(), u.list_taken.fullType());
        check("alternative of a list, global variable's type", v.fullType(), global_list_taken.fullType());
    }
    {
        # the references are bound with no lock held, and the store is made again as well
        Bound v;
        v.a = (\n,);
        u.bound.a = (\n,);
        global_bound.a = (\n,);
        check("alternative with a reference, member's type", v.fullType(), u.bound.fullType());
        check("alternative with a reference, global variable's type", v.fullType(), global_bound.fullType());
    }
}

#! unions where the target of a longer path has the type of an element of another alternative one level above
typedef TwoHashes = *union<hash<string, hash<string, list<list<int>>>>, hash<string, list<list<int>>>>;
typedef TwoLists = *union<list<list<list<list<int>>>>, list<list<list<int>>>>;
typedef TwoValues = *union<hash<string, hash<string, hash<string, list<int>>>>, hash<string, hash<string, list<int>>>>;
typedef TwoReferences = *union<hash<string, hash<string, list<reference<int>>>>, hash<string, list<reference<int>>>>;
typedef InnerUnion = union<hash<string, *list<reference<int>>>, hash<string, *list<reference<string>>>>;
typedef TwoUnions = *union<hash<string, InnerUnion>, hash<string, auto>>;

hashdecl NestedLists {
    *list<list<int>> a;
}

typedef BesideDecl = *union<hash<NestedLists>, hash<string, list<softlist<string>>>, hash<string, *list<list<int>>>>;

class TwoLevels {
    public {
        TwoHashes hashes;
        TwoLists lists;
        TwoValues values;
        TwoReferences references;
        TwoUnions pushed;
        TwoUnions unshifted;
        BesideDecl beside_decl;
    }
}

our TwoHashes global_hashes;
our TwoLists global_lists;
our TwoValues global_values;
our TwoReferences global_references;
our TwoUnions global_pushed;

#! the containers on the way to the target get the same alternative too if the store is made again
sub chosen_alternative_two_levels() {
    TwoLevels u();
    {
        TwoHashes v;
        v.a.b = (new It(),);
        u.hashes.a.b = (new It(),);
        global_hashes.a.b = (new It(),);
        check("two levels of hashes, local variable", {"a": {"b": (L,)}}, v);
        check("two levels of hashes, member", v, u.hashes);
        check("two levels of hashes, member's type", v.fullType(), u.hashes.fullType());
        check("two levels of hashes, global variable", v, global_hashes);
        check("two levels of hashes, global variable's type", v.fullType(), global_hashes.fullType());
    }
    {
        TwoHashes v;
        remove u.hashes;
        remove global_hashes;
        v.a.b += (new It(),);
        u.hashes.a.b += (new It(),);
        global_hashes.a.b += (new It(),);
        check("+=, two levels of hashes, member", v, u.hashes);
        check("+=, two levels of hashes, member's type", v.fullType(), u.hashes.fullType());
        check("+=, two levels of hashes, global variable's type", v.fullType(), global_hashes.fullType());
    }
    {
        TwoLists v;
        v[0][0] = (new It(),);
        u.lists[0][0] = (new It(),);
        global_lists[0][0] = (new It(),);
        check("two levels of lists, local variable", (((L,),),), v);
        check("two levels of lists, member", v, u.lists);
        check("two levels of lists, member's type", v.fullType(), u.lists.fullType());
        check("two levels of lists, global variable's type", v.fullType(), global_lists.fullType());
    }
    {
        TwoValues v;
        v.a.b = {"k": new It()};
        u.values.a.b = {"k": new It()};
        global_values.a.b = {"k": new It()};
        check("two levels, hash with a list, local variable", {"a": {"b": {"k": L}}}, v);
        check("two levels, hash with a list, member", v, u.values);
        check("two levels, hash with a list, member's type", v.fullType(), u.values.fullType());
        check("two levels, hash with a list, global variable's type", v.fullType(), global_values.fullType());
    }
    {
        # variables without a type, so that each reference gets its type by the store
        auto n0 = 1;
        auto n1 = 1;
        auto n2 = 1;
        TwoReferences v;
        v.a.b = (\n0,);
        u.references.a.b = (\n1,);
        global_references.a.b = (\n2,);
        check("two levels, reference, member's type", v.fullType(), u.references.fullType());
        check("two levels, reference, global variable's type", v.fullType(), global_references.fullType());
    }
    {
        auto n0 = 1;
        auto n1 = 1;
        auto n2 = 1;
        TwoUnions v;
        push v.a.b, \n0;
        push u.pushed.a.b, \n1;
        push global_pushed.a.b, \n2;
        check("push, union in a union, member's type", v.fullType(), u.pushed.fullType());
        check("push, union in a union, type of the member's element", v.a.fullType(), u.pushed.a.fullType());
        check("push, union in a union, global variable's type", v.fullType(), global_pushed.fullType());
        string err = "ok";
        try {
            u.pushed.c = 5;
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        check("push, union in a union, a later store to the member", "RUNTIME-TYPE-ERROR", err);
    }
    {
        auto n0 = 1;
        auto n1 = 1;
        TwoUnions v;
        unshift v.a.b, \n0;
        unshift u.unshifted.a.b, \n1;
        check("unshift, union in a union, member's type", v.fullType(), u.unshifted.fullType());
        check("unshift, union in a union, type of the member's element", v.a.fullType(), u.unshifted.a.fullType());
    }
    {
        BesideDecl v;
        v.a = (new It(),);
        u.beside_decl.a = (new It(),);
        check("alternative beside a hashdecl, local variable", {"a": (L,)}, v);
        check("alternative beside a hashdecl, member", v, u.beside_decl);
        check("alternative beside a hashdecl, member's type", v.fullType(), u.beside_decl.fullType());
    }
}

typedef ThirdLevel = union<hash<string, list<softlist<string>>>, hash<string, *list<list<int>>>>;
typedef SecondLevel = union<hash<string, list<int>>, hash<string, ThirdLevel>>;
typedef ThreeHashes = *union<hash<string, list<int>>, hash<string, SecondLevel>>;

class ThreeLevels {
    public {
        ThreeHashes hashes;
        Refused first;
        Taken second;
    }
}

#! three levels of unions, and two targets of one assignment, each with a union of its own
sub chosen_alternative_three_levels() {
    ThreeLevels u();
    ThreeHashes v;
    v.a.b.c = (new It(),);
    u.hashes.a.b.c = (new It(),);
    check("three levels of hashes, local variable", {"a": {"b": {"c": (L,)}}}, v);
    check("three levels of hashes, member", v, u.hashes);
    check("three levels of hashes, member's type", v.fullType(), u.hashes.fullType());
    check("three levels of hashes, type of the last container", "hash<string, *list<list<int>>>",
        u.hashes.a.b.fullType());
    (u.first.a, u.second.a) = ((new It(),), (new It(),));
    check("two targets, first", {"a": (L,)}, u.first);
    check("two targets, first type", "hash<string, *list<list<int>>>", u.first.fullType());
    check("two targets, second", {"a": (L,)}, u.second);
    check("two targets, second type", "hash<string, list<list<int>>>", u.second.fullType());
}

typedef References = *union<hash<string, *list<int>>, hash<string, *list<reference<int>>>>;

class ReferencesHolder {
    public {
        References u;
    }
}

#! runs code when its member gets a new type, as a reference to it is bound
class Notifier {
    public {
        auto r = 1;
        #! the notification that runs the code: the first one comes with the reference, the second one with its bind
        int at = 2;
        int calls = 0;
        *code action;
    }

    memberNotification(string name) {
        if (action && ++calls == at) {
            action();
        }
    }
}

#! the container is removed while the store waits for a reference to be bound: the next round makes a new one.  An
#! assignment takes the alternative of its first round again; the other operations select one as for a container that
#! never existed
sub container_removed() {
    hash<string, code> stores = {
        "push": sub (ReferencesHolder h, Notifier n) { push h.u.b, \n.r; },
        "unshift": sub (ReferencesHolder h, Notifier n) { unshift h.u.b, \n.r; },
        "+=": sub (ReferencesHolder h, Notifier n) { h.u.b += (\n.r,); },
        "=": sub (ReferencesHolder h, Notifier n) { h.u.b = (\n.r,); },
    };
    code outcome = string sub (code store, ReferencesHolder h, Notifier n) {
        try {
            store(h, n);
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
        return h.u.fullType();
    };
    foreach hash<auto> i in (stores.pairIterator()) {
        # the first alternative is selected, whose list takes no reference
        check(i.key + ", no container", "RUNTIME-TYPE-ERROR",
            outcome(i.value, new ReferencesHolder(), new Notifier()));
        ReferencesHolder h();
        h.u = cast<hash<string, *list<reference<int>>>>({});
        Notifier n();
        bool removed = False;
        n.action = sub () {
            removed = exists remove h.u;
        };
        check(i.key + ", container removed during the bind",
            i.key == "=" ? "hash<string, *list<reference<int>>>" : "RUNTIME-TYPE-ERROR", outcome(i.value, h, n));
        check(i.key + ", the container was there", True, removed);
    }
}

#! two threads write their own object with an iterator that reads the one of the other
sub threads() {
    foreach hash<auto> f in (Forms.pairIterator()) {
        code form = f.value[0];
        code read = f.value[1];
        reset();
        Target a();
        Target b();
        # both threads are in the iterator before one of them goes on
        Counter in_a(1);
        Counter in_b(1);
        It ia(sub () { if (ia.calls == 1) { in_a.dec(); in_b.waitForZero(); } read(b); });
        It ib(sub () { if (ib.calls == 1) { in_b.dec(); in_a.waitForZero(); } read(a); });
        Queue qa();
        Queue qb();
        background run_code(sub () { form(a, ia); }, qa);
        background run_code(sub () { form(b, ib); }, qb);
        check(f.key + ": first thread", "ok", qa.get());
        check(f.key + ": second thread", "ok", qb.get());
        check(f.key + ": value", f.value[2], read(a));
    }
}

switch (shift ARGV) {
    case "locks":
        locks();
        break;
    case "threads":
        threads();
        break;
    default:
        stderr.printf("usage: %s locks|threads\n", get_script_name());
        exit(1);
}
printf("%d checks\n", checks);
