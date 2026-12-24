#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# when map and select release the objects of a source whose type is not known: map-select-buffer.qtest runs it in every
# execution mode, where the output must be that of the AST interpreter

%modern
%disable-all-warnings

our string log = "";

class Item {
    public {
        int n;
        bool raises;
    }

    constructor(int n, bool raises = False) {
        self.n = n;
        self.raises = raises;
    }

    destructor() {
        log += "~" + n + " ";
        if (raises) {
            throw "DESTRUCTOR";
        }
    }
}

auto sub items(int n = 3) { return map new Item($1), xrange(1, n); }
auto sub item() { return new Item(9); }
auto sub raising() { return (new Item(1), new Item(2, True), new Item(3)); }
auto sub buf() { return new buffer<int64>((5, 6, 7)); }
auto sub show(auto v) { log += (v.typeCode() == NT_OBJECT ? v.n : v.size()) + " "; return v; }
auto sub num(auto v) { log += (v.typeCode() == NT_OBJECT ? v.n : v.size()) + " "; return 1; }
bool sub odd(auto v) {
    log += "?" + (v.typeCode() == NT_OBJECT ? v.n : v.size()) + " ";
    return v.typeCode() == NT_OBJECT ? v.n % 2 == 1 : True;
}
auto sub fail(auto v) { log += "fail "; throw "FAILED"; }
sub after() { log += "after "; }
auto sub second(auto x, auto y) { log += "call "; return x; }

hash<string, code> forms = {
    "map": sub () { auto v = map num($1), items(); after(); },
    "map objects": sub () { auto v = map show($1), items(); after(); },
    "map statement": sub () { map show($1), items(); after(); },
    "map condition": sub () { auto v = map num($1), items(), odd($1); after(); },
    "map condition objects": sub () { auto v = map show($1), items(), odd($1); after(); },
    "select": sub () { auto v = select items(), odd($1); after(); },
    "hash map": sub () { auto v = map {"k" + $#: num($1)}, items(); after(); },
    "hash map condition": sub () { auto v = map {"k" + $#: num($1)}, items(), odd($1); after(); },
    "map select": sub () { auto v = map num($1), (select items(), odd($1)); after(); },
    "map map condition": sub () { auto v = map num($1), (map show($1), items(), odd($1)); after(); },
    "fold map condition": sub () { auto v = foldl $1 + $2, (map num($1), items(), odd($1)); after(); },
    "first map condition": sub () { auto v = first True, (map num($1), items(), odd($1)); after(); },
    "first select": sub () { auto v = first True, (select items(), odd($1)); log += "have "; after(); },
    "foreach select": sub () { foreach auto x in (select items(), odd($1)) { show(x); } after(); },
    "foreach map condition": sub () { foreach auto x in (map show($1), items(), odd($1)) { log += "body "; } after(); },
    "one object": sub () { auto v = map num($1), item(); after(); },
    "one object select": sub () { auto v = select item(), odd($1); after(); },
    "one object chain": sub () { auto v = map num($1), (map show($1), item(), True); after(); },
    "argument": sub () { second((map num($1), items()), after()); },
    "argument select": sub () { second((select items(), odd($1)), after()); },
    "exception in the body": sub () { map fail($1), items(); },
    "exception in the condition": sub () { auto v = select items(), fail($1); },
    "exception in a chain": sub () { auto v = map num($1), (map fail($1), items(), True); },
    "exception in foreach": sub () { foreach auto x in (select items(), odd($1)) { fail(x); } },
    "exception of a destructor": sub () { map num($1), raising(); after(); },
    "exception of a destructor, select": sub () { auto v = select raising(), odd($1); after(); },
    "buffer": sub () { auto v = map show($1), buf(); after(); },
    "buffer select": sub () { auto v = select buf(), odd($1); after(); },
    "buffer chain": sub () { auto v = map show($1), (map show($1), buf(), odd($1)); after(); },
    "buffer exception": sub () { map fail($1), buf(); },
    "buffer foreach exception": sub () { foreach auto x in (map show($1), buf(), True) { fail(x); } },
};

for (int r = 0; r < (ARGV[0] ?? "1").toInt(); ++r) {
    foreach hash<auto> i in (forms.pairIterator()) {
        log = "";
        code c = i.value;
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            log += ex.err + " ";
        }
        printf("%s: %s\n", i.key, log + "end");
    }
}
