#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program of loop-size-hoist.qtest (qore#9879): each function has one loop that reads the size of a local list or
# string and one way to change it; no function has a second way, which could keep the compiler from its optimization

%modern
%allow-weak-references

string sub get(string s) { return s; }

class K {
    public { static int cnt = 0; }
    constructor(auto x) {
    }
}

# the output of the handlers of a function
our string out;

hashdecl H {
    auto v;
}

# string size(), nested block
string sub f1() {
    string o = "string size(), nested block:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { s += "k"; }
    }
    return o;
}

# string strlen(), nested block
string sub f2() {
    string o = "string strlen(), nested block:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + strlen(s);
        { s += "k"; }
    }
    return o;
}

# string size(), block in block
string sub f3() {
    string o = "string size(), block in block:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { { s += "k"; } }
    }
    return o;
}

# string size(), block in if
string sub f4() {
    string o = "string size(), block in if:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        if (q < 9) { { s += "k"; } }
    }
    return o;
}

# string size(), switch default
string sub f5() {
    string o = "string size(), switch default:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        switch (q) { default: s += "k"; }
    }
    return o;
}

# string strlen(), switch default
string sub f6() {
    string o = "string strlen(), switch default:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + strlen(s);
        switch (q) { default: s += "k"; }
    }
    return o;
}

# string size(), switch case
string sub f7() {
    string o = "string size(), switch case:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        switch (q) { case 0: case 1: s += "k"; break; default: break; }
    }
    return o;
}

# string size(), switch in if
string sub f8() {
    string o = "string size(), switch in if:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        if (q < 9) { switch (q) { default: s += "k"; } }
    }
    return o;
}

# string size(), on_exit
string sub f9() {
    string o = "string size(), on_exit:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        on_exit { s += "k"; }
    }
    return o;
}

# string strlen(), on_exit
string sub f10() {
    string o = "string strlen(), on_exit:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + strlen(s);
        on_exit { s += "k"; }
    }
    return o;
}

# string size(), on_success
string sub f11() {
    string o = "string size(), on_success:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        on_success { s = s + "k"; }
    }
    return o;
}

# string size(), handler in block
string sub f12() {
    string o = "string size(), handler in block:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        if (q < 9) { on_exit { s += "k"; } }
    }
    return o;
}

# string size(), context
string sub f13() {
    string o = "string size(), context:";
    hash<auto> ctx = {"a": (1, 2)};
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        context (ctx) { s += "k"; }
    }
    return o;
}

# string size(), index of a hash
string sub f14() {
    string o = "string size(), index of a hash:";
    hash<auto> tmp;
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { tmp{s += "k"} = 1; }
    }
    return o;
}

# string size(), index of a list
string sub f15() {
    string o = "string size(), index of a list:";
    list<int> nums = (1, 2);
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { nums[(s += "k") ? 0 : 1] = q; }
    }
    return o;
}

# string size(), block with a call
string sub f16() {
    string o = "string size(), block with a call:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { s += get("k"); }
    }
    return o;
}

# string size(), splice
string sub f17() {
    string o = "string size(), splice:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        splice s, 0, 0, "k";
    }
    return o;
}

# string size(), list literal
string sub f18() {
    string o = "string size(), list literal:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        auto z = (s += "k", 1);
    }
    return o;
}

# string size(), hash literal
string sub f19() {
    string o = "string size(), hash literal:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        auto z = {"a": (s += "k")};
    }
    return o;
}

# string size(), conditional
string sub f20() {
    string o = "string size(), conditional:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        auto z = q >= 0 ? (s += "k") : "";
    }
    return o;
}

# string size(), substitution
string sub f21() {
    string o = "string size(), substitution:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { s =~ s/a/aa/; }
    }
    return o;
}

# string size(), if
string sub f22() {
    string o = "string size(), if:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        if (q < 9) { s += "k"; }
    }
    return o;
}

# string size(), else
string sub f23() {
    string o = "string size(), else:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        if (q > 9) { ; } else { s += "k"; }
    }
    return o;
}

# string size(), unchanged
string sub f24() {
    string o = "string size(), unchanged:";
    string other = "";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        { other += "k"; }
    }
    return o;
}

# string strlen(), unchanged
string sub f25() {
    string o = "string strlen(), unchanged:";
    string other = "";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + strlen(s);
        { other += "k"; }
    }
    return o;
}

# string size(), unchanged switch
string sub f26() {
    string o = "string size(), unchanged switch:";
    string other = "";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        switch (q) { default: other += "k"; }
    }
    return o;
}

# string empty(), nested block
string sub f27() {
    string o = "string empty(), nested block:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.empty();
        { s += "k"; }
    }
    return o;
}

# string val(), nested block
string sub f28() {
    string o = "string val(), nested block:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.val();
        { s += "k"; }
    }
    return o;
}

# string empty(), on_exit
string sub f29() {
    string o = "string empty(), on_exit:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.empty();
        on_exit { s += "k"; }
    }
    return o;
}

# string val(), on_exit
string sub f30() {
    string o = "string val(), on_exit:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.val();
        on_exit { s += "k"; }
    }
    return o;
}

# string empty(), switch default
string sub f31() {
    string o = "string empty(), switch default:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.empty();
        switch (q) { default: s += "k"; }
    }
    return o;
}

# string val(), switch default
string sub f32() {
    string o = "string val(), switch default:";
    string s = "";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.val();
        switch (q) { default: s += "k"; }
    }
    return o;
}

# list size(), nested block
string sub f33() {
    string o = "list size(), nested block:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { l += 1; }
    }
    return o;
}

# list size(), push in block
string sub f34() {
    string o = "list size(), push in block:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { push l, 1; }
    }
    return o;
}

# list size(), switch
string sub f35() {
    string o = "list size(), switch:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        switch (q) { default: l += 1; }
    }
    return o;
}

# list size(), on_exit
string sub f36() {
    string o = "list size(), on_exit:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        on_exit { l += 1; }
    }
    return o;
}

# list size(), on_exit push
string sub f37() {
    string o = "list size(), on_exit push:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        on_exit { push l, 1; }
    }
    return o;
}

# list size(), context
string sub f38() {
    string o = "list size(), context:";
    hash<auto> ctx = {"a": (1, 2)};
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        context (ctx) { l += 1; }
    }
    return o;
}

# list size(), splice
string sub f39() {
    string o = "list size(), splice:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        splice l, 0, 1;
    }
    return o;
}

# list size(), splice insert
string sub f40() {
    string o = "list size(), splice insert:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        splice l, 0, 0, (1, 2);
    }
    return o;
}

# list size(), extract
string sub f41() {
    string o = "list size(), extract:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        auto z = extract l, 0, 1;
    }
    return o;
}

# list size(), list literal
string sub f42() {
    string o = "list size(), list literal:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        auto z = (l += 1, 2);
    }
    return o;
}

# list size(), conditional push
string sub f43() {
    string o = "list size(), conditional push:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        auto z = q >= 0 ? (push l, 1) : 0;
    }
    return o;
}

# list size(), conditional
string sub f44() {
    string o = "list size(), conditional:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        auto z = q >= 0 ? (l += 1) : 0;
    }
    return o;
}

# list size(), hash literal
string sub f45() {
    string o = "list size(), hash literal:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        auto z = {"a": (l += 1)};
    }
    return o;
}

# list size(), shift in block
string sub f46() {
    string o = "list size(), shift in block:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { shift l; }
    }
    return o;
}

# list size(), pop
string sub f47() {
    string o = "list size(), pop:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        pop l;
    }
    return o;
}

# list size(), push
string sub f48() {
    string o = "list size(), push:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        push l, 1;
    }
    return o;
}

# list size(), slice
string sub f49() {
    string o = "list size(), slice:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        l = l[1..];
    }
    return o;
}

# list size(), element
string sub f50() {
    string o = "list size(), element:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { l[l.size()] = q; }
    }
    return o;
}

# list size(), unchanged
string sub f51() {
    string o = "list size(), unchanged:";
    list<int> nums = (1, 2);
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { nums += 1; }
    }
    return o;
}

# while bound, grows in a block
string sub f52() {
    string o = "while bound, grows in a block:";
    list<int> l = (1, 2); int q = 0;
    while (q < l.size()) {
        ++q;
        { if (q < 5) { l += q; } }
    }
    return o + " " + q;
}

# for bound, grows in a block
string sub f53() {
    string o = "for bound, grows in a block:";
    list<int> l = (1, 2); int q = 0;
    for (; q < l.size(); ++q) {
        { if (q < 5) { l += q; } }
    }
    return o + " " + q;
}

# while bound, grows in a switch
string sub f54() {
    string o = "while bound, grows in a switch:";
    list<int> l = (1, 2); int q = 0;
    while (q < l.size()) {
        ++q;
        switch (q) { case 1: case 2: l += q; }
    }
    return o + " " + q;
}

# for bound, grows in a switch
string sub f55() {
    string o = "for bound, grows in a switch:";
    list<int> l = (1, 2); int q = 0;
    for (; q < l.size(); ++q) {
        switch (q) { case 1: case 2: l += q; }
    }
    return o + " " + q;
}

# while bound, grows in a handler
string sub f56() {
    string o = "while bound, grows in a handler:";
    list<int> l = (1, 2); int q = 0;
    while (q < l.size()) {
        ++q;
        on_exit { if (q < 5) { l += q; } }
    }
    return o + " " + q;
}

# for bound, grows in a handler
string sub f57() {
    string o = "for bound, grows in a handler:";
    list<int> l = (1, 2); int q = 0;
    for (; q < l.size(); ++q) {
        on_exit { if (q < 5) { l += q; } }
    }
    return o + " " + q;
}

# while bound, grows in an if
string sub f58() {
    string o = "while bound, grows in an if:";
    list<int> l = (1, 2); int q = 0;
    while (q < l.size()) {
        ++q;
        if (q < 5) { l += q; }
    }
    return o + " " + q;
}

# for bound, grows in an if
string sub f59() {
    string o = "for bound, grows in an if:";
    list<int> l = (1, 2); int q = 0;
    for (; q < l.size(); ++q) {
        if (q < 5) { l += q; }
    }
    return o + " " + q;
}

# list cut to its limit, splice
string sub f60() {
    string o = "list cut to its limit, splice:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        splice l, 0, 1;
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, shift in a block
string sub f61() {
    string o = "list cut to its limit, shift in a block:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { shift l; }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, extract in an if
string sub f62() {
    string o = "list cut to its limit, extract in an if:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        if (n < 50) { auto z = extract l, 0, 1; }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, shift
string sub f63() {
    string o = "list cut to its limit, shift:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        shift l;
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, object declaration
string sub f64() {
    string o = "list cut to its limit, object declaration:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { K z(shift l); }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, list declaration
string sub f65() {
    string o = "list cut to its limit, list declaration:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { list<auto> z(shift l, 1); }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, typed list declaration
string sub f66() {
    string o = "list cut to its limit, typed list declaration:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { list<*int> z(shift l); }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, hash declaration
string sub f67() {
    string o = "list cut to its limit, hash declaration:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { hash<H> z({"v": shift l}); }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, new object
string sub f68() {
    string o = "list cut to its limit, new object:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        { auto z = new K(shift l); }
    }
    return o + " " + n + " " + l.size();
}

# list cut to its limit, case value
string sub f69() {
    string o = "list cut to its limit, case value:";
    list<int> l = (1, 2, 3, 4, 5); int n = 0;
    while (l.size() > 2) {
        if (++n > 9) {
            break;
        }
        switch (1) { case 1: shift l; }
    }
    return o + " " + n + " " + l.size();
}

# string filled to its size, block
string sub f70() {
    string o = "string filled to its size, block:";
    string s = "a"; int n = 0;
    while (s.size() < 4) {
        if (++n > 9) {
            break;
        }
        { s = s + "a"; }
    }
    return o + " " + n + " " + s.size();
}

# string filled to its size, switch
string sub f71() {
    string o = "string filled to its size, switch:";
    string s = "a"; int n = 0;
    while (s.size() < 4) {
        if (++n > 9) {
            break;
        }
        switch (n) { default: s += "a"; }
    }
    return o + " " + n + " " + s.size();
}

# selectors evaluated in the loop, block
string sub f72() {
    string o = "selectors evaluated in the loop, block:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        { i += 1; }
    }
    return o;
}

# selectors evaluated in the loop, switch
string sub f73() {
    string o = "selectors evaluated in the loop, switch:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        switch (i) { default: i += 1; }
    }
    return o;
}

# selectors evaluated in the loop, handler
string sub f74() {
    string o = "selectors evaluated in the loop, handler:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        on_exit { i += 1; }
    }
    return o;
}

# selectors evaluated in the loop, object declaration
string sub f75() {
    string o = "selectors evaluated in the loop, object declaration:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        K z(i += 1);
    }
    return o;
}

# selectors evaluated in the loop, list declaration
string sub f76() {
    string o = "selectors evaluated in the loop, list declaration:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        list<int> z(i += 1);
    }
    return o;
}

# selectors evaluated in the loop, key of an element
string sub f77() {
    string o = "selectors evaluated in the loop, key of an element:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0; hash<auto> h;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        h{"a" + (i += 1)} = 1;
    }
    return o;
}

# selectors evaluated in the loop, index of an element
string sub f78() {
    string o = "selectors evaluated in the loop, index of an element:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0; list<auto> li;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        li[i += 1] = 1;
    }
    return o;
}

# selectors evaluated in the loop, unchanged
string sub f79() {
    string o = "selectors evaluated in the loop, unchanged:";
    list<int> nums = (10, 20, 30, 40, 50, 60, 70, 80); int i = 0; hash<auto> h;
    foreach auto x in (nums[i..i + 2, 5, i]) {
        o += " " + x;
        switch (x) { default: h.a = i; }
    }
    return o;
}

# size in a handler's loop
string sub f80() {
    string o = "size in a handler's loop:";
    string s = "ab"; int q = 0;
    if (!q) {
        on_exit {
            for (int p = 0; p < 3; ++p) {
                o += " " + s.size();
                on_exit { s += "k"; }
            }
        }
        ++q;
    }
    return o;
}

# list with a weak reference, push to it
string sub f81() {
    string o = "list with a weak reference, push to it:";
    list<int> l = (1, 2); list<int> w := l; int n = 0;
    while (l.size() < 5) {
        if (++n > 9) {
            break;
        }
        { push w, 1; }
    }
    return o + " " + n + " " + l.size();
}

# list with a weak reference, shift of it
string sub f82() {
    string o = "list with a weak reference, shift of it:";
    list<int> l = (1, 2, 3, 4); list<int> w := l; int n = 0;
    while (l.size() > 1) {
        if (++n > 9) {
            break;
        }
        { shift w; }
    }
    return o + " " + n + " " + l.size();
}

# list with a weak reference, change of the variable
string sub f83() {
    string o = "list with a weak reference, change of the variable:";
    list<int> l = (1, 2); list<int> w := l; int n = 0;
    while (w.size() < 5) {
        if (++n > 9) {
            break;
        }
        { push l, 1; }
    }
    return o + " " + n + " " + w.size();
}

# list with a weak reference, in a hash
string sub f84() {
    string o = "list with a weak reference, in a hash:";
    list<int> l = (1, 2); hash<auto> h; h.w := l; int n = 0;
    while (l.size() < 5) {
        if (++n > 9) {
            break;
        }
        { push h.w, 1; }
    }
    return o + " " + n + " " + l.size();
}

# handler before the loop, size
string sub f85() {
    string o = "handler before the loop, size:";
    list<int> l = (1, 2, 3);
    out = o;
    on_exit {
        push l, 9;
        out += " " + l.size();
    }
    for (int q = 0; q < l.size(); ++q) {
        if (q == 1) {
            return "";
        }
    }
    return "no return in the loop";
}

# handler before the loop, success
string sub f86() {
    string o = "handler before the loop, success:";
    list<int> l = (1, 2, 3);
    out = o;
    on_success {
        push l, 9;
        out += " " + l.size();
    }
    for (int q = 0; q < l.size(); ++q) {
        if (q == 1) {
            return "";
        }
    }
    return "no return in the loop";
}

# handler before the loop, its own loop
string sub f87() {
    string o = "handler before the loop, its own loop:";
    list<int> l = (1, 2, 3); int n = 0;
    out = o;
    on_exit {
        while (l.size() < 5) {
            if (++n > 9) {
                break;
            }
            l += 1;
        }
        out += " " + n + " " + l.size();
    }
    for (int q = 0; q < l.size(); ++q) {
        if (q == 1) {
            return "";
        }
    }
    return "no return in the loop";
}

# list size(), harmless assertion
string sub f88() {
    string o = "list size(), harmless assertion:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        @assert(q < 9);
    }
    return o;
}

# list size(), harmless exists
string sub f89() {
    string o = "list size(), harmless exists:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { bool b = exists o; }
    }
    return o;
}

# list size(), harmless static variable
string sub f90() {
    string o = "list size(), harmless static variable:";
    list<int> l = (1, 2, 3, 4, 5);
    for (int q = 0; q < 3; ++q) {
        o += " " + l.size();
        { int z = K::cnt; }
    }
    return o;
}

# string size(), key of a hash that is read
string sub f91() {
    string o = "string size(), key of a hash that is read:";
    string s = "abc";
    hash<auto> h = {"abck": 1};
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        auto z = h{s += "k"};
    }
    return o;
}

# string size(), exists
string sub f92() {
    string o = "string size(), exists:";
    string s = "abc";
    hash<auto> h = {"abck": 1};
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        bool b = exists h{s += "k"};
    }
    return o;
}

# string size(), switch expression
string sub f93() {
    string o = "string size(), switch expression:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        switch (s += "k") { case "x": break; default: break; }
    }
    return o;
}

list<code> rows = (\f1(), \f2(), \f3(), \f4(), \f5(), \f6(), \f7(), \f8(), \f9(), \f10(), \f11(), \f12(), \f13(),
    \f14(), \f15(), \f16(), \f17(), \f18(), \f19(), \f20(), \f21(), \f22(), \f23(), \f24(), \f25(), \f26(), \f27(),
    \f28(), \f29(), \f30(), \f31(), \f32(), \f33(), \f34(), \f35(), \f36(), \f37(), \f38(), \f39(), \f40(), \f41(),
    \f42(), \f43(), \f44(), \f45(), \f46(), \f47(), \f48(), \f49(), \f50(), \f51(), \f52(), \f53(), \f54(), \f55(),
    \f56(), \f57(), \f58(), \f59(), \f60(), \f61(), \f62(), \f63(), \f64(), \f65(), \f66(), \f67(), \f68(), \f69(),
    \f70(), \f71(), \f72(), \f73(), \f74(), \f75(), \f76(), \f77(), \f78(), \f79(), \f80(), \f81(), \f82(), \f83(),
    \f84(), \f85(), \f86(), \f87(), \f88(), \f89(), \f90(),
    \f91(), \f92(), \f93(),);

int rounds = ARGV[0] ? ARGV[0].toInt() : 1;
# the functions become hot in the rounds; the output of a round that differs from the first one is printed too
hash<string, string> first;
for (int i = 0; i < rounds; ++i) {
    foreach code c in (rows) {
        out = "";
        string s = c();
        s += out;
        string k = "row " + $#;
        if (first{k} !== s) {
            printf("%s\n", s);
            first{k} = s;
        }
    }
}

# variables of the top-level code, which functions change without a reference
list<int> top_list = (1, 2);
string top_string = "a";
list<int> top_nums = (10, 20, 30, 40, 50, 60, 70, 80);
int top_index = 0;
int top_count = 0;

sub grow_list() { push top_list, 1; }
sub grow_string() { top_string += "a"; }
sub next_index() { ++top_index; }
int sub grow_get() { push top_list, 1; return 1; }

class Grower {
    destructor() { push top_list, 1; }
    auto memberGate(string m) { push top_list, 1; return 1; }
}

while (top_list.size() < 5) {
    if (++top_count > 9) { break; }
    switch (top_count) { default: grow_list(); }
}
printf("top-level list, function in a switch: %d %d
", top_count, top_list.size());
top_count = 0;
while (top_list.size() < 9) {
    if (++top_count > 9) { break; }
    { list<int> z = (grow_get(), 2); }
}
printf("top-level list, function in a list: %d %d
", top_count, top_list.size());
top_count = 0;
while (top_string.size() < 5) {
    if (++top_count > 9) { break; }
    { grow_string(); }
}
printf("top-level string, function in a block: %d %d
", top_count, top_string.size());
Grower grower();
top_count = 0;
while (top_list.size() < 12) {
    if (++top_count > 9) { break; }
    auto z = grower.missing;
}
printf("top-level list, member gate: %d %d
", top_count, top_list.size());
top_count = 0;
while (top_list.size() < 15) {
    if (++top_count > 9) { break; }
    auto z = new Grower();
    z = 1;
}
printf("top-level list, destructor: %d %d
", top_count, top_list.size());
string top_out;
foreach auto x in (top_nums[top_index..top_index + 2, 5, top_index]) {
    top_out += " " + x;
    next_index();
}
printf("top-level selectors, function:%s
", top_out);
