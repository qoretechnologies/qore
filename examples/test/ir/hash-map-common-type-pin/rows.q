#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o. -- SPDX-License-Identifier: MIT
%modern
%allow-weak-references

# The hash map operator keeps the declarations that the common type of its values names while it runs, and releases them
# when it ends, on every path (see hash-map-common-type-pin.qtest).  Each row prints the number of types whose
# declarations are kept, relative to the start of the row, at the evaluation of each value and after the row; the rows
# with a deleted Program print 1 if a type of its declarations is not freed.

hashdecl Rec {
    int a;
}

hashdecl Other {
    string b;
}

enum Color { Red = 1, Green = 2 }

class Item {
    public {
        int a;
    }
    constructor(int a) {
        self.a = a;
    }
}

# an iterator that is no builtin iterator
class Values inherits AbstractIterator<int> {
    private {
        int size;
        int pos = 0;
    }

    constructor(int size) {
        self.size = size;
    }

    bool next() {
        if (pos < size) {
            ++pos;
            return True;
        }
        pos = 0;
        return False;
    }

    bool valid() {
        return pos > 0;
    }

    int getValue() {
        return pos;
    }
}

our int base;
our list<int> seen;
# the threads that ask to be cancelled
our Queue<int> cancel_requests();
our Queue<int> never();

int sub pins() {
    # debug-builtin-guard: hash-map-common-type-pin.qtest runs this script with a debug library only
    return call_function("dbg_type_decl_pin_count");
}

nothing sub note() {
    seen += pins() - base;
}

auto sub rec(int i) { note(); return <Rec>{"a": i}; }
auto sub recs(int i) { note(); return (<Rec>{"a": i},); }
auto sub item(int i) { note(); return new Item(i); }
auto sub color(int i) { note(); return i == 2 ? Color::Green : Color::Red; }
auto sub num(int i) { note(); return i; }
auto sub opt(int i) { note(); return i == 2 ? NOTHING : <Rec>{"a": i}; }
auto sub last_num(int i) { note(); return i == 3 ? i : <Rec>{"a": i}; }
auto sub both(int i) { note(); return i == 2 ? <Other>{"b": "x"} : <Rec>{"a": i}; }
auto sub fail(int i) {
    note();
    if (i == 3) {
        throw "ROW-ERROR", "raised by the value";
    }
    return <Rec>{"a": i};
}
# as fail(), for a value more: a condition rejects one before it
auto sub fail_late(int i) {
    note();
    if (i == 4) {
        throw "ROW-ERROR", "raised by the value";
    }
    return <Rec>{"a": i};
}
# a value whose type names the declaration, but which does not hold it
auto sub closure(int i) { note(); return hash<Rec> sub (hash<Rec> r) { return r; }; }
# objects that are read through weak references
our list<auto> weak_refs;
auto sub weak(int i) { note(); return weak_refs[i - 1]; }
auto sub leave(int i) {
    note();
    if (i == 3) {
        thread_exit;
    }
    return <Rec>{"a": i};
}
auto sub cancelled(int i) {
    note();
    if (i == 3) {
        # the main thread cancels this one, which waits for nothing else
        cancel_requests.push(gettid());
        never.get();
    }
    return <Rec>{"a": i};
}
bool sub accept(int i) { return i != 2; }

auto sub map_one_key(code f, auto src) { return map {"k": f($1)}, src; }
auto sub map_keys(code f, auto src) { return map {"k" + $1: f($1)}, src; }
auto sub map_select(code f, auto src) { return map {"k": f($1)}, src, accept($1); }
# the same with a source that is declared as a list
auto sub list_one_key(code f, list<int> src) { return map {"k": f($1)}, src; }
auto sub list_select(code f, list<int> src) { return map {"k": f($1)}, src, accept($1); }
# the exception is handled in the function of the operator
auto sub caught(code f, auto src) {
    try {
        return map {"k": f($1)}, src;
    } catch (hash<ExceptionInfo> ex) {
        note();
        return ex;
    }
}
auto sub list_caught(code f, list<int> src) {
    try {
        return map {"k": f($1)}, src;
    } catch (hash<ExceptionInfo> ex) {
        note();
        return ex;
    }
}
auto sub list_select_caught(code f, list<int> src) {
    try {
        return map {"k": f($1)}, src, accept($1);
    } catch (hash<ExceptionInfo> ex) {
        note();
        return ex;
    }
}
# the key and the value are members of each element
auto sub map_members(list<auto> src) { return map {$1.key: $1.value}, src; }
# the same with a source of hashes, for which compiled code has an operation of its own (hashmap.twokeys)
auto sub map_hash_members(list<hash<auto>> src) { return map {$1.key: $1.value}, src; }
auto sub map_nested(auto src) { return map {"k": (map {"n": rec($1)}, (1, 2)).n}, src; }

nothing sub row(string name, code c) {
    base = pins();
    seen = ();
    string result;
    try {
        result = c().fullType();
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    printf("%s=%s, %y, after %d\n", name, result, seen, pins() - base);
}

nothing sub run_in_thread(code f, Counter done) {
    on_exit done.dec();
    try {
        map_one_key(f, (1, 2, 3, 4));
    } catch (hash<ExceptionInfo> ex) {
        seen += -1;
    }
}

nothing sub thread_row(string name, code f, bool cancel = False) {
    base = pins();
    seen = ();
    Counter done(1);
    background run_in_thread(f, done);
    if (cancel) {
        cancel_thread(cancel_requests.get(), name);
    }
    done.waitForZero();
    printf("%s=%y, after %d\n", name, seen, pins() - base);
}

# the number of types that are built from declarations of Programs and are not freed, after all that can be are freed
int sub live_types() {
    # debug-builtin-guard: hash-map-common-type-pin.qtest runs this script with a debug library only
    call_function("dbg_wait_bg_compile_idle");
    call_function("dbg_type_retirement_free");
    return call_function("dbg_type_retirement_info")."live mortal derived types";
}

# the first value has a type of a Program that is deleted; the values that replace it have no type of their own
auto sub deleted_program(int i, auto other) {
    seen += live_types() > base ? 1 : 0;
    if (i > 1) {
        return other;
    }
    Program p(PO_NEW_STYLE);
    p.parse("hashdecl Gone { int a = 1; } list<hash<Gone>> sub make() { return (<Gone>{},); }", "gone");
    auto rv = p.callFunction("make");
    delete p;
    return rv;
}

# the declaration is there until the operator and its result are gone, or until the values have no common type
nothing sub deleted_row(string name, auto other) {
    base = live_types();
    seen = ();
    string result = map_one_key(auto sub (int i) { return deleted_program(i, other); }, (1, 2, 3, 4)).fullType();
    printf("%s=%s, %y, after %d\n", name, result, seen, live_types() - base);
}

nothing sub main() {
    list<int> l = (1, 2, 3);
    row("one key", auto sub () { return map_one_key(\rec(), l); });
    row("keys", auto sub () { return map_keys(\rec(), l); });
    row("lists", auto sub () { return map_one_key(\recs(), l); });
    row("objects", auto sub () { return map_one_key(\item(), l); });
    row("enum values", auto sub () { return map_one_key(\color(), l); });
    row("closures", auto sub () { return map_one_key(\closure(), l); });
    {
        list<Item> items = map new Item($1), l;
        weak_refs = ();
        foreach Item item in (items) {
            hash<auto> h = {};
            h.ref := item;
            push weak_refs, h;
        }
        row("weak references", auto sub () { return map {"k": weak($1).ref}, l; });
        remove weak_refs;
    }
    foreach string kind in ("records", "objects") {
        list<auto> src = map ("key": "k", "value": kind == "records" ? <Rec>{"a": $1} : new Item($1)), l;
        row("members, " + kind, auto sub () { return map_members(src); });
        list<hash<auto>> hashes = map {} + $1, src;
        row("members of hashes, " + kind, auto sub () { return map_hash_members(hashes); });
    }
    row("ints", auto sub () { return map_one_key(\num(), l); });
    row("optional", auto sub () { return map_one_key(\opt(), l); });
    row("no common type at the end", auto sub () { return map_one_key(\last_num(), l); });
    row("two declarations", auto sub () { return map_one_key(\both(), l); });
    row("iterator", auto sub () { return map_one_key(\rec(), new Values(3)); });
    row("single value", auto sub () { return map_one_key(\rec(), 1); });
    row("condition", auto sub () { return map_select(\rec(), (1, 2, 3, 4)); });
    row("condition, first rejected", auto sub () { return map_select(\rec(), (2, 3, 4)); });
    row("condition, iterator", auto sub () { return map_select(\rec(), new Values(4)); });
    row("nested", auto sub () { return map_nested(l); });
    row("exception", auto sub () { return map_one_key(\fail(), (1, 2, 3, 4)); });
    row("exception, iterator", auto sub () { return map_one_key(\fail(), new Values(4)); });
    row("exception, condition", auto sub () { return map_select(\fail_late(), (1, 2, 3, 4)); });
    row("exception handled", auto sub () { return caught(\fail(), (1, 2, 3, 4)); });
    row("list, one key", auto sub () { return list_one_key(\rec(), l); });
    row("list, enum values", auto sub () { return list_one_key(\color(), l); });
    row("list, no common type at the end", auto sub () { return list_one_key(\last_num(), l); });
    row("list, exception", auto sub () { return list_one_key(\fail(), (1, 2, 3, 4)); });
    row("list, exception handled", auto sub () { return list_caught(\fail(), (1, 2, 3, 4)); });
    row("list, condition", auto sub () { return list_select(\rec(), (1, 2, 3, 4)); });
    row("list, condition, no common type at the end", auto sub () { return list_select(\last_num(), l); });
    row("list, condition, exception", auto sub () { return list_select(\fail_late(), (1, 2, 3, 4)); });
    row("list, condition, exception handled", auto sub () { return list_select_caught(\fail_late(), (1, 2, 3, 4)); });
    deleted_row("deleted Program", NOTHING);
    deleted_row("deleted Program, no common type at the end", 1);
    thread_row("thread exit", \leave());
    thread_row("thread cancelled", \cancelled(), True);
}

for (int i = 0, int rounds = (ARGV[0] ?? "1").toInt(); i < rounds; ++i) {
    main();
}
