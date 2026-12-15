%modern
%allow-weak-references

class Item {
    public {
        int a = 1;
        string pub = "p";
    }
    private {
        int priv = 42;
    }

    int foo() {
        return a;
    }

    hash<auto> plusFromInside(hash<auto> rhs) {
        return self + rhs;
    }

    list<string> keysFromInside() {
        return keys self;
    }

    static hash<auto> plusHash(auto obj, hash<auto> rhs) {
        return obj + rhs;
    }

    static auto keysOf(auto obj) {
        return keys obj;
    }
}

class Empty {
}

our *hash<auto> dtor_plus_result;
our *list<string> dtor_keys_result;

class DtorProbe {
    public {
        int x = 10;
    }
    destructor() {
        dtor_plus_result = self + {"y": 20};
        dtor_keys_result = keys self;
    }
}

class Holder {
    public {
        auto m;
    }
}

class MyIter inherits AbstractBidirectionalIterator {
    private {
        int i = 0;
    }
    bool next() { return ++i <= 2; }
    bool prev() { return --i >= 1; }
    auto getValue() { return i; }
    bool valid() { return i >= 1 && i <= 2; }
    nothing reset() { i = 0; }
}

hash<auto!> sub make_weak_hash_item() {
    hash<auto!> h = {};
    {
        Item c();
        h.o := c;
    }
    return h;
}

list<auto!> sub make_weak_list_item() {
    list<auto!> l = (0,);
    {
        Item c();
        l[0] := c;
    }
    return l;
}

Holder sub make_weak_holder_item() {
    Holder h();
    {
        Item c();
        h.m := c;
    }
    return h;
}

hash<auto!> sub make_weak_hash_empty() {
    hash<auto!> h = {};
    {
        Empty e();
        h.o := e;
    }
    return h;
}

hash<auto!> sub make_weak_iter() {
    hash<auto!> h = {};
    {
        MyIter it();
        h.it := it;
    }
    return h;
}

hash<auto!> sub make_weak_list_iter() {
    hash<auto!> h = {};
    {
        ListIterator it((1, 2));
        h.it := it;
    }
    return h;
}

auto sub make_strong_deleted_item() {
    Item c();
    auto r = c;
    delete c;
    return r;
}

auto sub make_strong_deleted_empty() {
    Empty e();
    auto r = e;
    delete e;
    return r;
}

sub check_deleted_ex(string label, string cls, code<auto()> fn) {
    try {
        auto v = fn();
        printf("FAIL %s: returned %s (%y)\n", label, v.type(), v);
        return;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "OBJECT-ALREADY-DELETED") {
            printf("FAIL %s: wrong err=%s desc=%s\n", label, ex.err, ex.desc);
            return;
        }
        if (index(ex.desc, cls) < 0) {
            printf("FAIL %s: missing class %s in desc=%s\n", label, cls, ex.desc);
            return;
        }
        printf("OK %s: OBJECT-ALREADY-DELETED (%s)\n", label, cls);
    }
}

auto sub do_plus(auto l, auto r) {
    return l + r;
}

auto sub do_keys(auto x) {
    return keys x;
}

auto sub do_elements(auto x) {
    return elements x;
}

sub main() {
    hash<auto!> wh = make_weak_hash_item();
    list<auto!> wl = make_weak_list_item();
    Holder wm = make_weak_holder_item();
    hash<auto!> we = make_weak_hash_empty();
    auto si = make_strong_deleted_item();
    auto se = make_strong_deleted_empty();

    # 1. Operator + with deleted object and hash (both orders, weak & strong, empty & non-empty)
    check_deleted_ex("weak_hash_obj + hash", "Item", auto sub () { return do_plus(wh.o, {"b": 2}); });
    check_deleted_ex("weak_hash_obj + empty_hash", "Item", auto sub () { return do_plus(wh.o, {}); });
    check_deleted_ex("hash + weak_hash_obj", "Item", auto sub () { return do_plus({"b": 2}, wh.o); });
    check_deleted_ex("empty_hash + weak_hash_obj", "Item", auto sub () { return do_plus({}, wh.o); });
    check_deleted_ex("weak_list_obj + hash", "Item", auto sub () { return do_plus(wl[0], {"b": 2}); });
    check_deleted_ex("weak_member_obj + hash", "Item", auto sub () { return do_plus(wm.m, {"b": 2}); });
    check_deleted_ex("strong_obj + hash", "Item", auto sub () { return do_plus(si, {"b": 2}); });
    check_deleted_ex("strong_obj + empty_hash", "Item", auto sub () { return do_plus(si, {}); });
    check_deleted_ex("hash + strong_obj", "Item", auto sub () { return do_plus({"b": 2}, si); });
    check_deleted_ex("empty_hash + strong_obj", "Item", auto sub () { return do_plus({}, si); });
    check_deleted_ex("weak_empty_obj + empty_hash", "Empty", auto sub () { return do_plus(we.o, {}); });
    check_deleted_ex("empty_hash + weak_empty_obj", "Empty", auto sub () { return do_plus({}, we.o); });
    check_deleted_ex("strong_empty_obj + hash", "Empty", auto sub () { return do_plus(se, {"b": 2}); });
    check_deleted_ex("class_ctx deleted + hash", "Item", auto sub () { return Item::plusHash(wh.o, {"b": 2}); });

    # 2. Operator keys on deleted object (direct, class context, functional iterators)
    check_deleted_ex("keys weak_hash_obj", "Item", auto sub () { return do_keys(wh.o); });
    check_deleted_ex("keys weak_list_obj", "Item", auto sub () { return do_keys(wl[0]); });
    check_deleted_ex("keys weak_member_obj", "Item", auto sub () { return do_keys(wm.m); });
    check_deleted_ex("keys strong_obj", "Item", auto sub () { return do_keys(si); });
    check_deleted_ex("keys weak_empty_obj", "Empty", auto sub () { return do_keys(we.o); });
    check_deleted_ex("keys class_ctx deleted", "Item", auto sub () { return Item::keysOf(wh.o); });
    check_deleted_ex("map keys weak_hash_obj", "Item", auto sub () { return map $1, keys wh.o; });
    check_deleted_ex("select keys weak_hash_obj", "Item", auto sub () { return select (keys wh.o), True; });
    check_deleted_ex("foldl keys weak_hash_obj", "Item", auto sub () { return foldl $1 + $2, keys wh.o; });

    # 3. Live operand behavior preserved (+ and keys, outside/inside class, weak live ref, destructor)
    Item live();
    hash<auto!> wh_live = {};
    wh_live.o := live;
    printf("live + hash: %y\n", do_plus(live, {"a": 99, "c": 3}));
    printf("hash + live: %y\n", do_plus({"a": 99, "c": 3}, live));
    printf("live + empty: %y\n", do_plus(live, {}));
    printf("empty + live: %y\n", do_plus({}, live));
    printf("weak_live + hash: %y\n", do_plus(wh_live.o, {"c": 3}));
    printf("hash + weak_live: %y\n", do_plus({"c": 3}, wh_live.o));
    printf("live inside + hash: %y\n", live.plusFromInside({"c": 3}));
    printf("keys live: %y\n", do_keys(live));
    printf("keys weak_live: %y\n", do_keys(wh_live.o));
    printf("keys live inside: %y\n", live.keysFromInside());
    printf("map keys live: %y\n", map $1, keys live);
    {
        DtorProbe dp();
    }
    printf("dtor self + hash: %y\n", dtor_plus_result);
    printf("dtor keys self: %y\n", dtor_keys_result);

    # 4. Non-hash + with deleted object (documented scalar/list/object semantics preserved, no crash)
    printf("del + 1: %y\n", do_plus(wh.o, 1));
    printf("1 + del: %y\n", do_plus(1, wh.o));
    printf("del + str: %y\n", do_plus(wh.o, "x"));
    printf("str + del: %y\n", do_plus("x", wh.o));
    printf("list + del len: %d\n", (do_plus((1,), wh.o)).size());
    printf("del + list len: %d\n", (do_plus(wh.o, (1,))).size());
    printf("del + NOTHING same: %y\n", do_plus(wh.o, NOTHING) == wh.o);
    printf("NOTHING + del same: %y\n", do_plus(NOTHING, wh.o) == wh.o);
    printf("del + live same: %y\n", do_plus(wh.o, live) == wh.o);

    # 5. Sibling operators on deleted objects
    check_deleted_ex("hash += weak_del", "Item", auto sub () { hash<auto> h = {"z": 1}; h += wh.o; return h; });
    check_deleted_ex("obj += weak_del", "Item", auto sub () { Item x(); x += wh.o; return x; });
    check_deleted_ex("weak_del += hash", "Item", auto sub () { auto h2 = make_weak_hash_item(); h2.o += {"b": 2}; return h2.o; });
    check_deleted_ex("weak_del += empty", "Item", auto sub () { auto h2 = make_weak_hash_item(); h2.o += {}; return h2.o; });
    check_deleted_ex("weak_del -= key", "Item", auto sub () { auto h2 = make_weak_hash_item(); h2.o -= "a"; return h2.o; });
    check_deleted_ex("strong_del += hash", "Item", auto sub () { auto r = make_strong_deleted_item(); r += {"b": 2}; return r; });
    check_deleted_ex("strong_del -= key", "Item", auto sub () { auto r = make_strong_deleted_item(); r -= "a"; return r; });
    check_deleted_ex("slice weak_del", "Item", auto sub () { return wh.o{"a", "pub"}; });
    check_deleted_ex("weak_del.keys()", "Item", auto sub () { return wh.o.keys(); });
    check_deleted_ex("weak_del.foo()", "Item", auto sub () { return wh.o.foo(); });
    check_deleted_ex("weak_del.a = 2", "\"a\"", auto sub () { wh.o.a = 2; return 1; });
    check_deleted_ex("delete weak_del.a", "Item", auto sub () { delete wh.o.a; return 1; });
    check_deleted_ex("remove weak_del.a", "Item", auto sub () { return remove wh.o.a; });
    printf("elements weak_del: %d\n", do_elements(wh.o));
    printf("elements strong_del: %d\n", do_elements(si));
    printf("weak_del.a: %y\n", wh.o.a);
    printf("exists weak_del: %y\n", exists wh.o);
    printf("exists weak_del.a: %y\n", exists wh.o.a);
    printf("not weak_del: %y\n", !wh.o);
    printf("weak_del == weak_del: %y\n", wh.o == wh.o);
    printf("weak_del == live: %y\n", wh.o == live);
    printf("weak_del instanceof Item: %y\n", wh.o instanceof Item);
    printf("cast weak_del: %y\n", cast<Item>(wh.o) == wh.o);

    # 6. Deleted AbstractIterator objects in functional & loop operators
    hash<auto!> wi = make_weak_iter();
    hash<auto!> wli = make_weak_list_iter();
    check_deleted_ex("map weak_iter", "MyIter", auto sub () { return map $1, wi.it; });
    check_deleted_ex("select weak_iter", "MyIter", auto sub () { return select wi.it, True; });
    check_deleted_ex("foldl weak_iter", "MyIter", auto sub () { return foldl $1 + $2, wi.it; });
    check_deleted_ex("foldr weak_iter", "MyIter", auto sub () { return foldr $1 + $2, wi.it; });
    check_deleted_ex("foreach weak_iter", "MyIter", auto sub () {
        list<auto> r = ();
        foreach auto x in (wi.it) { push r, x; }
        return r;
    });
    check_deleted_ex("map weak_list_iter", "ListIterator", auto sub () { return map $1, wli.it; });
    check_deleted_ex("foreach weak_list_iter", "ListIterator", auto sub () {
        list<auto> r = ();
        foreach auto x in (wli.it) { push r, x; }
        return r;
    });

    # 7. Statically typed object and direct try/catch (non-closure Invoke lowering for AddAny and KeysAny)
    {
        Item c_typed();
        Item r_typed = c_typed;
        delete c_typed;
        try {
            auto x = r_typed + {"b": 2};
            printf("FAIL typed_obj + hash: returned %y\n", x);
        } catch (hash<ExceptionInfo> ex) {
            printf("OK typed_obj + hash: %s (%s)\n", ex.err, index(ex.desc, "Item") >= 0 ? "Item" : ex.desc);
        }
        try {
            auto x = {"b": 2} + r_typed;
            printf("FAIL hash + typed_obj: returned %y\n", x);
        } catch (hash<ExceptionInfo> ex) {
            printf("OK hash + typed_obj: %s (%s)\n", ex.err, index(ex.desc, "Item") >= 0 ? "Item" : ex.desc);
        }
        try {
            auto k = keys r_typed;
            printf("FAIL keys typed_obj: returned %y\n", k);
        } catch (hash<ExceptionInfo> ex) {
            printf("OK keys typed_obj: %s (%s)\n", ex.err, index(ex.desc, "Item") >= 0 ? "Item" : ex.desc);
        }
    }
    try {
        auto x = wh.o + {"b": 2};
        printf("FAIL direct weak + hash: returned %y\n", x);
    } catch (hash<ExceptionInfo> ex) {
        printf("OK direct weak + hash: %s (%s)\n", ex.err, index(ex.desc, "Item") >= 0 ? "Item" : ex.desc);
    }
    try {
        auto k = keys wh.o;
        printf("FAIL direct keys weak: returned %y\n", k);
    } catch (hash<ExceptionInfo> ex) {
        printf("OK direct keys weak: %s (%s)\n", ex.err, index(ex.desc, "Item") >= 0 ? "Item" : ex.desc);
    }

    # 8. hash(object) and ObjectIterator / iterator() callers of getRuntimeMemberHash
    printf("hash(live): %y\n", hash(live));
    try {
        auto h = hash(wh.o);
        printf("FAIL hash(weak_del): returned %y\n", h);
    } catch (hash<ExceptionInfo> ex) {
        printf("OK hash(weak_del): %s\n", ex.err);
    }
    try {
        ObjectIterator oi(wh.o);
        printf("FAIL ObjectIterator(weak_del): %y\n", oi.next());
    } catch (hash<ExceptionInfo> ex) {
        printf("OK ObjectIterator(weak_del): %s\n", ex.err);
    }
    check_deleted_ex("weak_del.iterator()", "Item", auto sub () { return wh.o.iterator(); });
}

main();
