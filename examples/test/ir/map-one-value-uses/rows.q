#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the value of map over a single value, which can be the value of a variable or of a member of a literal as it is, as an
# element of a list or hash literal, an argument, an operand and an assigned value, and the variable or the member
# afterwards; map-one-value-uses.qtest runs it in every execution mode, where the output must be that of the AST
# interpreter

%modern
%disable-all-warnings

class Item {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }
}

# a time stamp in microseconds and other numbers that are not small
int sub v_int() { return 1766550000000000; }
int sub v_large() { return 9000000000000000007; }
int sub v_small() { return 7; }
float sub v_float() { return 1.5; }
float sub v_nan() { return -@nan@; }
bool sub v_bool() { return True; }
string sub v_string() { return "a text of some length " + 5; }
date sub v_date() { return 2026-12-24 + 1s; }
hash<string, int> sub v_hash() { return {"z": 1766550000000000}; }
Item sub v_item() { return new Item(5); }

# other values of the same types
int sub w_int() { return 1766550000000001; }
int sub w_large() { return 9000000000000000008; }
int sub w_small() { return 8; }
float sub w_float() { return 2.5; }
float sub w_nan() { return 2.5; }
bool sub w_bool() { return False; }
string sub w_string() { return "another text of some length " + 6; }
date sub w_date() { return 2026-12-24 + 2s; }
hash<string, int> sub w_hash() { return {"z": 1766550000000001}; }
Item sub w_item() { return new Item(6); }

auto sub id(auto v) { return v; }

auto sub change(reference<auto> r, auto v) {
    r = v;
    return 1;
}

string sub text(auto v) {
    return exists v ? v.type() + (v.typeCode() == NT_OBJECT ? " " + v.n : sprintf(" %y", v)) : "no value";
}

auto sub f0() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p1(int b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f1() { return p1(v_int()); }
auto sub f2() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p3(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f3() { return p3(v_int()); }
auto sub f4() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p5(int b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f5() { return p5(v_int()); }
auto sub f6() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p7(int b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f7() { return p7(v_int()); }
auto sub f8() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_int();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p9(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_int();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f9() { return p9(v_int()); }
auto sub f10() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p11(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f11() { return p11(v_int()); }
auto sub f12() {
    int b = v_int();
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p13(int b) {
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f13() { return p13(v_int()); }
auto sub f14() {
    int b = v_int();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p15(int b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f15() { return p15(v_int()); }
auto sub f16() {
    int b = v_int();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p17(int b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f17() { return p17(v_int()); }
auto sub f18() {
    int b = v_int();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p19(int b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f19() { return p19(v_int()); }
auto sub f20() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub p21(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f21() { return p21(v_int()); }
auto sub f22() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_int()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p23(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_int()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f23() { return p23(v_int()); }
auto sub f24() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub p25(int b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f25() { return p25(v_int()); }
auto sub f26() {
    int b = v_int();
    hash<auto> h = {"c": (b = w_int()), "d": v_int(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p27(int b) {
    hash<auto> h = {"c": (b = w_int()), "d": v_int(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f27() { return p27(v_int()); }
auto sub f28() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f29() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f30() {
    int b = v_int();
    list<int> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f31() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f32() {
    int b = v_int();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f33() {
    int b = v_int();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f34() {
    int b = v_int();
    list<int> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f35() {
    int b = v_int();
    hash<auto> h = {"a": (select b, True), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f36() {
    int b = v_int();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f37() {
    int b = v_int();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f38() {
    int b = v_int();
    list<int> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f39() {
    int b = v_int();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f40() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int())};
    return text(h.a) + ", " + text(b);
}
auto sub f41() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f42() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f43() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "b": (map $1, v_int())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f44() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "b": 1};
    string r = text(h.a);
    b = v_int();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f45() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "b": 1};
    return h.a;
}
auto sub f46() {
    int b = v_int();
    list<int> l = ((map $1, v_int()), (map $1, v_int()));
    return text(l[1]) + ", " + text(b);
}
auto sub f47() {
    int b = v_int();
    auto l = ((map $1, v_int()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f48() {
    int b = v_int();
    hash<auto> h = {"a": {"c": (map $1, v_int())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f49() {
    int b = v_int();
    return text(({"a": (map $1, v_int()), "b": 1}).a);
}
auto sub f50() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "c": (b = w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f51() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "c": (remove b), "d": v_int()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f52() {
    int b = v_int();
    hash<auto> h = {"a": (map $1, v_int()), "c": change(\b, w_int()), "d": v_int()};
    return text(h.a) + ", " + text(b);
}
auto sub f53() {
    int b = v_int();
    hash<auto> h = {"c": (b = w_int()), "d": v_int(), "a": (map $1, v_int())};
    return text(h.a) + ", " + text(b);
}
auto sub f54() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p55(int b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f55() { return p55(v_large()); }
auto sub f56() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p57(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f57() { return p57(v_large()); }
auto sub f58() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p59(int b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f59() { return p59(v_large()); }
auto sub f60() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p61(int b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f61() { return p61(v_large()); }
auto sub f62() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_large();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p63(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_large();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f63() { return p63(v_large()); }
auto sub f64() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p65(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f65() { return p65(v_large()); }
auto sub f66() {
    int b = v_large();
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p67(int b) {
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f67() { return p67(v_large()); }
auto sub f68() {
    int b = v_large();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p69(int b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f69() { return p69(v_large()); }
auto sub f70() {
    int b = v_large();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p71(int b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f71() { return p71(v_large()); }
auto sub f72() {
    int b = v_large();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p73(int b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f73() { return p73(v_large()); }
auto sub f74() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub p75(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f75() { return p75(v_large()); }
auto sub f76() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_large()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p77(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_large()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f77() { return p77(v_large()); }
auto sub f78() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub p79(int b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f79() { return p79(v_large()); }
auto sub f80() {
    int b = v_large();
    hash<auto> h = {"c": (b = w_large()), "d": v_large(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p81(int b) {
    hash<auto> h = {"c": (b = w_large()), "d": v_large(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f81() { return p81(v_large()); }
auto sub f82() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f83() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f84() {
    int b = v_large();
    list<int> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f85() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f86() {
    int b = v_large();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f87() {
    int b = v_large();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f88() {
    int b = v_large();
    list<int> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f89() {
    int b = v_large();
    hash<auto> h = {"a": (select b, True), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f90() {
    int b = v_large();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f91() {
    int b = v_large();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f92() {
    int b = v_large();
    list<int> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f93() {
    int b = v_large();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f94() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large())};
    return text(h.a) + ", " + text(b);
}
auto sub f95() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f96() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f97() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "b": (map $1, v_large())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f98() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "b": 1};
    string r = text(h.a);
    b = v_large();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f99() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "b": 1};
    return h.a;
}
auto sub f100() {
    int b = v_large();
    list<int> l = ((map $1, v_large()), (map $1, v_large()));
    return text(l[1]) + ", " + text(b);
}
auto sub f101() {
    int b = v_large();
    auto l = ((map $1, v_large()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f102() {
    int b = v_large();
    hash<auto> h = {"a": {"c": (map $1, v_large())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f103() {
    int b = v_large();
    return text(({"a": (map $1, v_large()), "b": 1}).a);
}
auto sub f104() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "c": (b = w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f105() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "c": (remove b), "d": v_large()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f106() {
    int b = v_large();
    hash<auto> h = {"a": (map $1, v_large()), "c": change(\b, w_large()), "d": v_large()};
    return text(h.a) + ", " + text(b);
}
auto sub f107() {
    int b = v_large();
    hash<auto> h = {"c": (b = w_large()), "d": v_large(), "a": (map $1, v_large())};
    return text(h.a) + ", " + text(b);
}
auto sub f108() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p109(int b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f109() { return p109(v_small()); }
auto sub f110() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p111(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f111() { return p111(v_small()); }
auto sub f112() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p113(int b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f113() { return p113(v_small()); }
auto sub f114() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p115(int b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f115() { return p115(v_small()); }
auto sub f116() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_small();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p117(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_small();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f117() { return p117(v_small()); }
auto sub f118() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p119(int b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f119() { return p119(v_small()); }
auto sub f120() {
    int b = v_small();
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p121(int b) {
    list<int> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f121() { return p121(v_small()); }
auto sub f122() {
    int b = v_small();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p123(int b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f123() { return p123(v_small()); }
auto sub f124() {
    int b = v_small();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p125(int b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f125() { return p125(v_small()); }
auto sub f126() {
    int b = v_small();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p127(int b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f127() { return p127(v_small()); }
auto sub f128() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub p129(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f129() { return p129(v_small()); }
auto sub f130() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_small()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p131(int b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_small()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f131() { return p131(v_small()); }
auto sub f132() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub p133(int b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f133() { return p133(v_small()); }
auto sub f134() {
    int b = v_small();
    hash<auto> h = {"c": (b = w_small()), "d": v_small(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p135(int b) {
    hash<auto> h = {"c": (b = w_small()), "d": v_small(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f135() { return p135(v_small()); }
auto sub f136() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f137() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f138() {
    int b = v_small();
    list<int> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f139() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f140() {
    int b = v_small();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f141() {
    int b = v_small();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f142() {
    int b = v_small();
    list<int> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f143() {
    int b = v_small();
    hash<auto> h = {"a": (select b, True), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f144() {
    int b = v_small();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f145() {
    int b = v_small();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f146() {
    int b = v_small();
    list<int> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f147() {
    int b = v_small();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f148() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small())};
    return text(h.a) + ", " + text(b);
}
auto sub f149() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f150() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f151() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "b": (map $1, v_small())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f152() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "b": 1};
    string r = text(h.a);
    b = v_small();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f153() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "b": 1};
    return h.a;
}
auto sub f154() {
    int b = v_small();
    list<int> l = ((map $1, v_small()), (map $1, v_small()));
    return text(l[1]) + ", " + text(b);
}
auto sub f155() {
    int b = v_small();
    auto l = ((map $1, v_small()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f156() {
    int b = v_small();
    hash<auto> h = {"a": {"c": (map $1, v_small())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f157() {
    int b = v_small();
    return text(({"a": (map $1, v_small()), "b": 1}).a);
}
auto sub f158() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "c": (b = w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f159() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "c": (remove b), "d": v_small()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f160() {
    int b = v_small();
    hash<auto> h = {"a": (map $1, v_small()), "c": change(\b, w_small()), "d": v_small()};
    return text(h.a) + ", " + text(b);
}
auto sub f161() {
    int b = v_small();
    hash<auto> h = {"c": (b = w_small()), "d": v_small(), "a": (map $1, v_small())};
    return text(h.a) + ", " + text(b);
}
auto sub f162() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p163(float b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f163() { return p163(v_float()); }
auto sub f164() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p165(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f165() { return p165(v_float()); }
auto sub f166() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p167(float b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f167() { return p167(v_float()); }
auto sub f168() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p169(float b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f169() { return p169(v_float()); }
auto sub f170() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_float();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p171(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_float();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f171() { return p171(v_float()); }
auto sub f172() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p173(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f173() { return p173(v_float()); }
auto sub f174() {
    float b = v_float();
    list<float> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p175(float b) {
    list<float> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f175() { return p175(v_float()); }
auto sub f176() {
    float b = v_float();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p177(float b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f177() { return p177(v_float()); }
auto sub f178() {
    float b = v_float();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p179(float b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f179() { return p179(v_float()); }
auto sub f180() {
    float b = v_float();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p181(float b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f181() { return p181(v_float()); }
auto sub f182() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub p183(float b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f183() { return p183(v_float()); }
auto sub f184() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_float()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p185(float b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_float()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f185() { return p185(v_float()); }
auto sub f186() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub p187(float b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f187() { return p187(v_float()); }
auto sub f188() {
    float b = v_float();
    hash<auto> h = {"c": (b = w_float()), "d": v_float(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p189(float b) {
    hash<auto> h = {"c": (b = w_float()), "d": v_float(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f189() { return p189(v_float()); }
auto sub f190() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f191() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f192() {
    float b = v_float();
    list<float> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f193() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f194() {
    float b = v_float();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f195() {
    float b = v_float();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f196() {
    float b = v_float();
    list<float> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f197() {
    float b = v_float();
    hash<auto> h = {"a": (select b, True), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f198() {
    float b = v_float();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f199() {
    float b = v_float();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f200() {
    float b = v_float();
    list<float> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f201() {
    float b = v_float();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f202() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float())};
    return text(h.a) + ", " + text(b);
}
auto sub f203() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f204() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f205() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "b": (map $1, v_float())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f206() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "b": 1};
    string r = text(h.a);
    b = v_float();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f207() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "b": 1};
    return h.a;
}
auto sub f208() {
    float b = v_float();
    list<float> l = ((map $1, v_float()), (map $1, v_float()));
    return text(l[1]) + ", " + text(b);
}
auto sub f209() {
    float b = v_float();
    auto l = ((map $1, v_float()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f210() {
    float b = v_float();
    hash<auto> h = {"a": {"c": (map $1, v_float())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f211() {
    float b = v_float();
    return text(({"a": (map $1, v_float()), "b": 1}).a);
}
auto sub f212() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "c": (b = w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f213() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "c": (remove b), "d": v_float()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f214() {
    float b = v_float();
    hash<auto> h = {"a": (map $1, v_float()), "c": change(\b, w_float()), "d": v_float()};
    return text(h.a) + ", " + text(b);
}
auto sub f215() {
    float b = v_float();
    hash<auto> h = {"c": (b = w_float()), "d": v_float(), "a": (map $1, v_float())};
    return text(h.a) + ", " + text(b);
}
auto sub f216() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p217(float b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f217() { return p217(v_nan()); }
auto sub f218() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p219(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f219() { return p219(v_nan()); }
auto sub f220() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p221(float b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f221() { return p221(v_nan()); }
auto sub f222() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p223(float b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f223() { return p223(v_nan()); }
auto sub f224() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_nan();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p225(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_nan();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f225() { return p225(v_nan()); }
auto sub f226() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p227(float b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f227() { return p227(v_nan()); }
auto sub f228() {
    float b = v_nan();
    list<float> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p229(float b) {
    list<float> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f229() { return p229(v_nan()); }
auto sub f230() {
    float b = v_nan();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p231(float b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f231() { return p231(v_nan()); }
auto sub f232() {
    float b = v_nan();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p233(float b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f233() { return p233(v_nan()); }
auto sub f234() {
    float b = v_nan();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p235(float b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f235() { return p235(v_nan()); }
auto sub f236() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub p237(float b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f237() { return p237(v_nan()); }
auto sub f238() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_nan()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p239(float b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_nan()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f239() { return p239(v_nan()); }
auto sub f240() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub p241(float b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f241() { return p241(v_nan()); }
auto sub f242() {
    float b = v_nan();
    hash<auto> h = {"c": (b = w_nan()), "d": v_nan(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p243(float b) {
    hash<auto> h = {"c": (b = w_nan()), "d": v_nan(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f243() { return p243(v_nan()); }
auto sub f244() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f245() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f246() {
    float b = v_nan();
    list<float> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f247() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f248() {
    float b = v_nan();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f249() {
    float b = v_nan();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f250() {
    float b = v_nan();
    list<float> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f251() {
    float b = v_nan();
    hash<auto> h = {"a": (select b, True), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f252() {
    float b = v_nan();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f253() {
    float b = v_nan();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f254() {
    float b = v_nan();
    list<float> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f255() {
    float b = v_nan();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f256() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan())};
    return text(h.a) + ", " + text(b);
}
auto sub f257() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f258() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f259() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "b": (map $1, v_nan())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f260() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "b": 1};
    string r = text(h.a);
    b = v_nan();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f261() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "b": 1};
    return h.a;
}
auto sub f262() {
    float b = v_nan();
    list<float> l = ((map $1, v_nan()), (map $1, v_nan()));
    return text(l[1]) + ", " + text(b);
}
auto sub f263() {
    float b = v_nan();
    auto l = ((map $1, v_nan()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f264() {
    float b = v_nan();
    hash<auto> h = {"a": {"c": (map $1, v_nan())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f265() {
    float b = v_nan();
    return text(({"a": (map $1, v_nan()), "b": 1}).a);
}
auto sub f266() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "c": (b = w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f267() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "c": (remove b), "d": v_nan()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f268() {
    float b = v_nan();
    hash<auto> h = {"a": (map $1, v_nan()), "c": change(\b, w_nan()), "d": v_nan()};
    return text(h.a) + ", " + text(b);
}
auto sub f269() {
    float b = v_nan();
    hash<auto> h = {"c": (b = w_nan()), "d": v_nan(), "a": (map $1, v_nan())};
    return text(h.a) + ", " + text(b);
}
auto sub f270() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p271(bool b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f271() { return p271(v_bool()); }
auto sub f272() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p273(bool b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f273() { return p273(v_bool()); }
auto sub f274() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p275(bool b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f275() { return p275(v_bool()); }
auto sub f276() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p277(bool b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f277() { return p277(v_bool()); }
auto sub f278() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_bool();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p279(bool b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_bool();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f279() { return p279(v_bool()); }
auto sub f280() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p281(bool b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f281() { return p281(v_bool()); }
auto sub f282() {
    bool b = v_bool();
    list<bool> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p283(bool b) {
    list<bool> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f283() { return p283(v_bool()); }
auto sub f284() {
    bool b = v_bool();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p285(bool b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f285() { return p285(v_bool()); }
auto sub f286() {
    bool b = v_bool();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p287(bool b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f287() { return p287(v_bool()); }
auto sub f288() {
    bool b = v_bool();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p289(bool b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f289() { return p289(v_bool()); }
auto sub f290() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub p291(bool b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f291() { return p291(v_bool()); }
auto sub f292() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_bool()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p293(bool b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_bool()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f293() { return p293(v_bool()); }
auto sub f294() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub p295(bool b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f295() { return p295(v_bool()); }
auto sub f296() {
    bool b = v_bool();
    hash<auto> h = {"c": (b = w_bool()), "d": v_bool(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p297(bool b) {
    hash<auto> h = {"c": (b = w_bool()), "d": v_bool(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f297() { return p297(v_bool()); }
auto sub f298() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f299() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f300() {
    bool b = v_bool();
    list<bool> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f301() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f302() {
    bool b = v_bool();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f303() {
    bool b = v_bool();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f304() {
    bool b = v_bool();
    list<bool> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f305() {
    bool b = v_bool();
    hash<auto> h = {"a": (select b, True), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f306() {
    bool b = v_bool();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f307() {
    bool b = v_bool();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f308() {
    bool b = v_bool();
    list<bool> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f309() {
    bool b = v_bool();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f310() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool())};
    return text(h.a) + ", " + text(b);
}
auto sub f311() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f312() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f313() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "b": (map $1, v_bool())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f314() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "b": 1};
    string r = text(h.a);
    b = v_bool();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f315() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "b": 1};
    return h.a;
}
auto sub f316() {
    bool b = v_bool();
    list<bool> l = ((map $1, v_bool()), (map $1, v_bool()));
    return text(l[1]) + ", " + text(b);
}
auto sub f317() {
    bool b = v_bool();
    auto l = ((map $1, v_bool()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f318() {
    bool b = v_bool();
    hash<auto> h = {"a": {"c": (map $1, v_bool())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f319() {
    bool b = v_bool();
    return text(({"a": (map $1, v_bool()), "b": 1}).a);
}
auto sub f320() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "c": (b = w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f321() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "c": (remove b), "d": v_bool()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f322() {
    bool b = v_bool();
    hash<auto> h = {"a": (map $1, v_bool()), "c": change(\b, w_bool()), "d": v_bool()};
    return text(h.a) + ", " + text(b);
}
auto sub f323() {
    bool b = v_bool();
    hash<auto> h = {"c": (b = w_bool()), "d": v_bool(), "a": (map $1, v_bool())};
    return text(h.a) + ", " + text(b);
}
auto sub f324() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p325(string b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f325() { return p325(v_string()); }
auto sub f326() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p327(string b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f327() { return p327(v_string()); }
auto sub f328() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p329(string b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f329() { return p329(v_string()); }
auto sub f330() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p331(string b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f331() { return p331(v_string()); }
auto sub f332() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_string();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p333(string b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_string();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f333() { return p333(v_string()); }
auto sub f334() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p335(string b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f335() { return p335(v_string()); }
auto sub f336() {
    string b = v_string();
    list<string> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p337(string b) {
    list<string> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f337() { return p337(v_string()); }
auto sub f338() {
    string b = v_string();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p339(string b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f339() { return p339(v_string()); }
auto sub f340() {
    string b = v_string();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p341(string b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f341() { return p341(v_string()); }
auto sub f342() {
    string b = v_string();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p343(string b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f343() { return p343(v_string()); }
auto sub f344() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub p345(string b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f345() { return p345(v_string()); }
auto sub f346() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_string()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p347(string b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_string()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f347() { return p347(v_string()); }
auto sub f348() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub p349(string b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f349() { return p349(v_string()); }
auto sub f350() {
    string b = v_string();
    hash<auto> h = {"c": (b = w_string()), "d": v_string(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p351(string b) {
    hash<auto> h = {"c": (b = w_string()), "d": v_string(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f351() { return p351(v_string()); }
auto sub f352() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f353() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f354() {
    string b = v_string();
    list<string> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f355() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f356() {
    string b = v_string();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f357() {
    string b = v_string();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f358() {
    string b = v_string();
    list<string> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f359() {
    string b = v_string();
    hash<auto> h = {"a": (select b, True), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f360() {
    string b = v_string();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f361() {
    string b = v_string();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f362() {
    string b = v_string();
    list<string> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f363() {
    string b = v_string();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f364() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string())};
    return text(h.a) + ", " + text(b);
}
auto sub f365() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f366() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f367() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "b": (map $1, v_string())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f368() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "b": 1};
    string r = text(h.a);
    b = v_string();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f369() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "b": 1};
    return h.a;
}
auto sub f370() {
    string b = v_string();
    list<string> l = ((map $1, v_string()), (map $1, v_string()));
    return text(l[1]) + ", " + text(b);
}
auto sub f371() {
    string b = v_string();
    auto l = ((map $1, v_string()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f372() {
    string b = v_string();
    hash<auto> h = {"a": {"c": (map $1, v_string())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f373() {
    string b = v_string();
    return text(({"a": (map $1, v_string()), "b": 1}).a);
}
auto sub f374() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "c": (b = w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f375() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "c": (remove b), "d": v_string()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f376() {
    string b = v_string();
    hash<auto> h = {"a": (map $1, v_string()), "c": change(\b, w_string()), "d": v_string()};
    return text(h.a) + ", " + text(b);
}
auto sub f377() {
    string b = v_string();
    hash<auto> h = {"c": (b = w_string()), "d": v_string(), "a": (map $1, v_string())};
    return text(h.a) + ", " + text(b);
}
auto sub f378() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p379(date b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f379() { return p379(v_date()); }
auto sub f380() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p381(date b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f381() { return p381(v_date()); }
auto sub f382() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p383(date b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f383() { return p383(v_date()); }
auto sub f384() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p385(date b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f385() { return p385(v_date()); }
auto sub f386() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_date();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p387(date b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_date();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f387() { return p387(v_date()); }
auto sub f388() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p389(date b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f389() { return p389(v_date()); }
auto sub f390() {
    date b = v_date();
    list<date> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p391(date b) {
    list<date> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f391() { return p391(v_date()); }
auto sub f392() {
    date b = v_date();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p393(date b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f393() { return p393(v_date()); }
auto sub f394() {
    date b = v_date();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p395(date b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f395() { return p395(v_date()); }
auto sub f396() {
    date b = v_date();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p397(date b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f397() { return p397(v_date()); }
auto sub f398() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub p399(date b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f399() { return p399(v_date()); }
auto sub f400() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_date()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p401(date b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_date()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f401() { return p401(v_date()); }
auto sub f402() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub p403(date b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f403() { return p403(v_date()); }
auto sub f404() {
    date b = v_date();
    hash<auto> h = {"c": (b = w_date()), "d": v_date(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p405(date b) {
    hash<auto> h = {"c": (b = w_date()), "d": v_date(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f405() { return p405(v_date()); }
auto sub f406() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f407() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f408() {
    date b = v_date();
    list<date> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f409() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f410() {
    date b = v_date();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f411() {
    date b = v_date();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f412() {
    date b = v_date();
    list<date> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f413() {
    date b = v_date();
    hash<auto> h = {"a": (select b, True), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f414() {
    date b = v_date();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f415() {
    date b = v_date();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f416() {
    date b = v_date();
    list<date> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f417() {
    date b = v_date();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f418() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date())};
    return text(h.a) + ", " + text(b);
}
auto sub f419() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f420() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f421() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "b": (map $1, v_date())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f422() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "b": 1};
    string r = text(h.a);
    b = v_date();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f423() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "b": 1};
    return h.a;
}
auto sub f424() {
    date b = v_date();
    list<date> l = ((map $1, v_date()), (map $1, v_date()));
    return text(l[1]) + ", " + text(b);
}
auto sub f425() {
    date b = v_date();
    auto l = ((map $1, v_date()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f426() {
    date b = v_date();
    hash<auto> h = {"a": {"c": (map $1, v_date())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f427() {
    date b = v_date();
    return text(({"a": (map $1, v_date()), "b": 1}).a);
}
auto sub f428() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "c": (b = w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f429() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "c": (remove b), "d": v_date()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f430() {
    date b = v_date();
    hash<auto> h = {"a": (map $1, v_date()), "c": change(\b, w_date()), "d": v_date()};
    return text(h.a) + ", " + text(b);
}
auto sub f431() {
    date b = v_date();
    hash<auto> h = {"c": (b = w_date()), "d": v_date(), "a": (map $1, v_date())};
    return text(h.a) + ", " + text(b);
}
auto sub f432() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p433(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f433() { return p433(v_hash()); }
auto sub f434() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p435(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f435() { return p435(v_hash()); }
auto sub f436() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p437(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f437() { return p437(v_hash()); }
auto sub f438() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p439(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f439() { return p439(v_hash()); }
auto sub f440() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_hash();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p441(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_hash();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f441() { return p441(v_hash()); }
auto sub f442() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p443(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f443() { return p443(v_hash()); }
auto sub f444() {
    hash<string, int> b = v_hash();
    list<hash<string, int>> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p445(hash<string, int> b) {
    list<hash<string, int>> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f445() { return p445(v_hash()); }
auto sub f446() {
    hash<string, int> b = v_hash();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p447(hash<string, int> b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f447() { return p447(v_hash()); }
auto sub f448() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p449(hash<string, int> b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f449() { return p449(v_hash()); }
auto sub f450() {
    hash<string, int> b = v_hash();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p451(hash<string, int> b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f451() { return p451(v_hash()); }
auto sub f452() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub p453(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f453() { return p453(v_hash()); }
auto sub f454() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_hash()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p455(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_hash()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f455() { return p455(v_hash()); }
auto sub f456() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub p457(hash<string, int> b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f457() { return p457(v_hash()); }
auto sub f458() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"c": (b = w_hash()), "d": v_hash(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p459(hash<string, int> b) {
    hash<auto> h = {"c": (b = w_hash()), "d": v_hash(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f459() { return p459(v_hash()); }
auto sub f460() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f461() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f462() {
    hash<string, int> b = v_hash();
    list<hash<string, int>> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f463() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f464() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f465() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f466() {
    hash<string, int> b = v_hash();
    list<hash<string, int>> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f467() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (select b, True), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f468() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f469() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f470() {
    hash<string, int> b = v_hash();
    list<hash<string, int>> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f471() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f472() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash())};
    return text(h.a) + ", " + text(b);
}
auto sub f473() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f474() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f475() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "b": (map $1, v_hash())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f476() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "b": 1};
    string r = text(h.a);
    b = v_hash();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f477() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "b": 1};
    return h.a;
}
auto sub f478() {
    hash<string, int> b = v_hash();
    list<hash<string, int>> l = ((map $1, v_hash()), (map $1, v_hash()));
    return text(l[1]) + ", " + text(b);
}
auto sub f479() {
    hash<string, int> b = v_hash();
    auto l = ((map $1, v_hash()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f480() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": {"c": (map $1, v_hash())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f481() {
    hash<string, int> b = v_hash();
    return text(({"a": (map $1, v_hash()), "b": 1}).a);
}
auto sub f482() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "c": (b = w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f483() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "c": (remove b), "d": v_hash()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f484() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"a": (map $1, v_hash()), "c": change(\b, w_hash()), "d": v_hash()};
    return text(h.a) + ", " + text(b);
}
auto sub f485() {
    hash<string, int> b = v_hash();
    hash<auto> h = {"c": (b = w_hash()), "d": v_hash(), "a": (map $1, v_hash())};
    return text(h.a) + ", " + text(b);
}
auto sub f486() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p487(Item b) {
    hash<auto> h = {"a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f487() { return p487(v_item()); }
auto sub f488() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub p489(Item b) {
    hash<auto> h = {"a": (map $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f489() { return p489(v_item()); }
auto sub f490() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub p491(Item b) {
    hash<auto> h = {"a": (map $1, b), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f491() { return p491(v_item()); }
auto sub f492() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub p493(Item b) {
    hash<auto> h = {"a": (map $1, b), "b": (map $1, b)};
    return text(h.a) + ", " + text(h.b);
}
auto sub f493() { return p493(v_item()); }
auto sub f494() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_item();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub p495(Item b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    string r = text(h.a);
    b = v_item();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f495() { return p495(v_item()); }
auto sub f496() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub p497(Item b) {
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return h.a;
}
auto sub f497() { return p497(v_item()); }
auto sub f498() {
    Item b = v_item();
    list<Item> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub p499(Item b) {
    list<Item> l = ((map $1, b), (map $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f499() { return p499(v_item()); }
auto sub f500() {
    Item b = v_item();
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub p501(Item b) {
    auto l = ((map $1, b), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f501() { return p501(v_item()); }
auto sub f502() {
    Item b = v_item();
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub p503(Item b) {
    hash<auto> h = {"a": {"c": (map $1, b)}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f503() { return p503(v_item()); }
auto sub f504() {
    Item b = v_item();
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub p505(Item b) {
    return text(({"a": (map $1, b), "b": 1}).a);
}
auto sub f505() { return p505(v_item()); }
auto sub f506() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub p507(Item b) {
    hash<auto> h = {"a": (map $1, b), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f507() { return p507(v_item()); }
auto sub f508() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_item()};
    return text(h.a) + ", " + text(h.c);
}
auto sub p509(Item b) {
    hash<auto> h = {"a": (map $1, b), "c": (remove b), "d": v_item()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f509() { return p509(v_item()); }
auto sub f510() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub p511(Item b) {
    hash<auto> h = {"a": (map $1, b), "c": change(\b, w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f511() { return p511(v_item()); }
auto sub f512() {
    Item b = v_item();
    hash<auto> h = {"c": (b = w_item()), "d": v_item(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub p513(Item b) {
    hash<auto> h = {"c": (b = w_item()), "d": v_item(), "a": (map $1, b)};
    return text(h.a) + ", " + text(b);
}
auto sub f513() { return p513(v_item()); }
auto sub f514() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f515() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b, True), "b": 1};
    return h.a;
}
auto sub f516() {
    Item b = v_item();
    list<Item> l = ((map $1, b, True), (map $1, b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f517() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, b, True), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f518() {
    Item b = v_item();
    hash<auto> h = {"a": (select b, True), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f519() {
    Item b = v_item();
    hash<auto> h = {"a": (select b, True), "b": 1};
    return h.a;
}
auto sub f520() {
    Item b = v_item();
    list<Item> l = ((select b, True), (select b, True));
    return text(l[1]) + ", " + text(b);
}
auto sub f521() {
    Item b = v_item();
    hash<auto> h = {"a": (select b, True), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f522() {
    Item b = v_item();
    hash<auto> h = {"a": (foldl $1, b), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f523() {
    Item b = v_item();
    hash<auto> h = {"a": (foldl $1, b), "b": 1};
    return h.a;
}
auto sub f524() {
    Item b = v_item();
    list<Item> l = ((foldl $1, b), (foldl $1, b));
    return text(l[1]) + ", " + text(b);
}
auto sub f525() {
    Item b = v_item();
    hash<auto> h = {"a": (foldl $1, b), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f526() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item())};
    return text(h.a) + ", " + text(b);
}
auto sub f527() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "b": 3};
    return text(h.a) + ", " + text(b);
}
auto sub f528() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "b": b};
    return text(h.a) + ", " + text(h.b) + ", " + text(b);
}
auto sub f529() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "b": (map $1, v_item())};
    return text(h.a) + ", " + text(h.b);
}
auto sub f530() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "b": 1};
    string r = text(h.a);
    b = v_item();
    return r + ", " + text(h.a) + ", " + text(b);
}
auto sub f531() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "b": 1};
    return h.a;
}
auto sub f532() {
    Item b = v_item();
    list<Item> l = ((map $1, v_item()), (map $1, v_item()));
    return text(l[1]) + ", " + text(b);
}
auto sub f533() {
    Item b = v_item();
    auto l = ((map $1, v_item()), 1);
    return text(l[0]) + ", " + text(l[1]);
}
auto sub f534() {
    Item b = v_item();
    hash<auto> h = {"a": {"c": (map $1, v_item())}, "b": 1};
    return text(h.a.c) + ", " + text(b);
}
auto sub f535() {
    Item b = v_item();
    return text(({"a": (map $1, v_item()), "b": 1}).a);
}
auto sub f536() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "c": (b = w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f537() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "c": (remove b), "d": v_item()};
    return text(h.a) + ", " + text(h.c);
}
auto sub f538() {
    Item b = v_item();
    hash<auto> h = {"a": (map $1, v_item()), "c": change(\b, w_item()), "d": v_item()};
    return text(h.a) + ", " + text(b);
}
auto sub f539() {
    Item b = v_item();
    hash<auto> h = {"c": (b = w_item()), "d": v_item(), "a": (map $1, v_item())};
    return text(h.a) + ", " + text(b);
}
auto sub p540(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f540() { return p540(v_int()); }
auto sub p541(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    list<int> h = ((map $1, m.k), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f541() { return p541(v_int()); }
auto sub p542(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f542() { return p542(v_int()); }
auto sub p543(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = string((map $1, m.k));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f543() { return p543(v_int()); }
auto sub p544(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    foreach auto x in (((map $1, m.k), (map $1, m.k))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f544() { return p544(v_int()); }
auto sub p545(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m.k), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f545() { return p545(v_int()); }
auto sub p546(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f546() { return p546(v_int()); }
auto sub p547(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    list<int> h = ((map m.k, 1), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f547() { return p547(v_int()); }
auto sub p548(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f548() { return p548(v_int()); }
auto sub p549(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = string((map m.k, 1));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f549() { return p549(v_int()); }
auto sub p550(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    foreach auto x in (((map m.k, 1), (map m.k, 1))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f550() { return p550(v_int()); }
auto sub p551(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m.k, 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f551() { return p551(v_int()); }
auto sub p552(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f552() { return p552(v_int()); }
auto sub p553(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    list<int> h = ((map $1, (map m.k, 1)), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f553() { return p553(v_int()); }
auto sub p554(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f554() { return p554(v_int()); }
auto sub p555(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = string((map $1, (map m.k, 1)));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f555() { return p555(v_int()); }
auto sub p556(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    foreach auto x in (((map $1, (map m.k, 1)), (map $1, (map m.k, 1)))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f556() { return p556(v_int()); }
auto sub p557(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m.k, 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f557() { return p557(v_int()); }
auto sub p558(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f558() { return p558(v_int()); }
auto sub p559(int b) {
    hash<auto> m = {"k": b};
    list<int> h = ((map $1, m.k), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f559() { return p559(v_int()); }
auto sub p560(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f560() { return p560(v_int()); }
auto sub p561(int b) {
    hash<auto> m = {"k": b};
    auto h = string((map $1, m.k));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f561() { return p561(v_int()); }
auto sub p562(int b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map $1, m.k), (map $1, m.k))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f562() { return p562(v_int()); }
auto sub p563(int b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m.k), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f563() { return p563(v_int()); }
auto sub p564(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f564() { return p564(v_int()); }
auto sub p565(int b) {
    hash<auto> m = {"k": b};
    list<int> h = ((map m.k, 1), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f565() { return p565(v_int()); }
auto sub p566(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f566() { return p566(v_int()); }
auto sub p567(int b) {
    hash<auto> m = {"k": b};
    auto h = string((map m.k, 1));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f567() { return p567(v_int()); }
auto sub p568(int b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map m.k, 1), (map m.k, 1))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f568() { return p568(v_int()); }
auto sub p569(int b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m.k, 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f569() { return p569(v_int()); }
auto sub p570(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f570() { return p570(v_int()); }
auto sub p571(int b) {
    hash<auto> m = {"k": b};
    list<int> h = ((map $1, (map m.k, 1)), 1);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f571() { return p571(v_int()); }
auto sub p572(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f572() { return p572(v_int()); }
auto sub p573(int b) {
    hash<auto> m = {"k": b};
    auto h = string((map $1, (map m.k, 1)));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f573() { return p573(v_int()); }
auto sub p574(int b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map $1, (map m.k, 1)), (map $1, (map m.k, 1)))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f574() { return p574(v_int()); }
auto sub p575(int b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m.k, 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f575() { return p575(v_int()); }
auto sub p576(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, m[0]), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f576() { return p576(v_int()); }
auto sub p577(int b) {
    list<int> m = (b, 1);
    list<int> h = ((map $1, m[0]), 1);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f577() { return p577(v_int()); }
auto sub p578(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f578() { return p578(v_int()); }
auto sub p579(int b) {
    list<int> m = (b, 1);
    auto h = string((map $1, m[0]));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f579() { return p579(v_int()); }
auto sub p580(int b) {
    list<int> m = (b, 1);
    auto h;
    foreach auto x in (((map $1, m[0]), (map $1, m[0]))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f580() { return p580(v_int()); }
auto sub p581(int b) {
    list<int> m = (b, 1);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m[0]), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f581() { return p581(v_int()); }
auto sub p582(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map m[0], 1), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f582() { return p582(v_int()); }
auto sub p583(int b) {
    list<int> m = (b, 1);
    list<int> h = ((map m[0], 1), 1);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f583() { return p583(v_int()); }
auto sub p584(int b) {
    list<int> m = (b, 1);
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f584() { return p584(v_int()); }
auto sub p585(int b) {
    list<int> m = (b, 1);
    auto h = string((map m[0], 1));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f585() { return p585(v_int()); }
auto sub p586(int b) {
    list<int> m = (b, 1);
    auto h;
    foreach auto x in (((map m[0], 1), (map m[0], 1))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f586() { return p586(v_int()); }
auto sub p587(int b) {
    list<int> m = (b, 1);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m[0], 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f587() { return p587(v_int()); }
auto sub p588(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, (map m[0], 1)), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f588() { return p588(v_int()); }
auto sub p589(int b) {
    list<int> m = (b, 1);
    list<int> h = ((map $1, (map m[0], 1)), 1);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f589() { return p589(v_int()); }
auto sub p590(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f590() { return p590(v_int()); }
auto sub p591(int b) {
    list<int> m = (b, 1);
    auto h = string((map $1, (map m[0], 1)));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f591() { return p591(v_int()); }
auto sub p592(int b) {
    list<int> m = (b, 1);
    auto h;
    foreach auto x in (((map $1, (map m[0], 1)), (map $1, (map m[0], 1)))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f592() { return p592(v_int()); }
auto sub p593(int b) {
    list<int> m = (b, 1);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m[0], 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f593() { return p593(v_int()); }
auto sub p594(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f594() { return p594(v_large()); }
auto sub p595(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f595() { return p595(v_large()); }
auto sub p596(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f596() { return p596(v_large()); }
auto sub p597(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f597() { return p597(v_large()); }
auto sub p598(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f598() { return p598(v_large()); }
auto sub p599(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f599() { return p599(v_large()); }
auto sub p600(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f600() { return p600(v_large()); }
auto sub p601(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f601() { return p601(v_large()); }
auto sub p602(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f602() { return p602(v_large()); }
auto sub p603(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f603() { return p603(v_large()); }
auto sub p604(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f604() { return p604(v_large()); }
auto sub p605(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f605() { return p605(v_large()); }
auto sub p606(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, m[0]), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f606() { return p606(v_large()); }
auto sub p607(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f607() { return p607(v_large()); }
auto sub p608(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map m[0], 1), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f608() { return p608(v_large()); }
auto sub p609(int b) {
    list<int> m = (b, 1);
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f609() { return p609(v_large()); }
auto sub p610(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, (map m[0], 1)), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f610() { return p610(v_large()); }
auto sub p611(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f611() { return p611(v_large()); }
auto sub p612(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f612() { return p612(v_small()); }
auto sub p613(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f613() { return p613(v_small()); }
auto sub p614(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f614() { return p614(v_small()); }
auto sub p615(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f615() { return p615(v_small()); }
auto sub p616(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f616() { return p616(v_small()); }
auto sub p617(int b) {
    hash<string, int> m = {"k": b, "z": 1};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f617() { return p617(v_small()); }
auto sub p618(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, m.k), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f618() { return p618(v_small()); }
auto sub p619(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f619() { return p619(v_small()); }
auto sub p620(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map m.k, 1), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f620() { return p620(v_small()); }
auto sub p621(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f621() { return p621(v_small()); }
auto sub p622(int b) {
    hash<auto> m = {"k": b};
    hash<string, int> h = {"a": (map $1, (map m.k, 1)), "b": 1};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f622() { return p622(v_small()); }
auto sub p623(int b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f623() { return p623(v_small()); }
auto sub p624(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, m[0]), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f624() { return p624(v_small()); }
auto sub p625(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f625() { return p625(v_small()); }
auto sub p626(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map m[0], 1), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f626() { return p626(v_small()); }
auto sub p627(int b) {
    list<int> m = (b, 1);
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f627() { return p627(v_small()); }
auto sub p628(int b) {
    list<int> m = (b, 1);
    hash<string, int> h = {"a": (map $1, (map m[0], 1)), "b": 1};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f628() { return p628(v_small()); }
auto sub p629(int b) {
    list<int> m = (b, 1);
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f629() { return p629(v_small()); }
auto sub p630(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    hash<string, float> h = {"a": (map $1, m.k), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f630() { return p630(v_nan()); }
auto sub p631(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    list<float> h = ((map $1, m.k), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f631() { return p631(v_nan()); }
auto sub p632(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f632() { return p632(v_nan()); }
auto sub p633(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = string((map $1, m.k));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f633() { return p633(v_nan()); }
auto sub p634(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    foreach auto x in (((map $1, m.k), (map $1, m.k))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f634() { return p634(v_nan()); }
auto sub p635(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m.k), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f635() { return p635(v_nan()); }
auto sub p636(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    hash<string, float> h = {"a": (map m.k, 1), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f636() { return p636(v_nan()); }
auto sub p637(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    list<float> h = ((map m.k, 1), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f637() { return p637(v_nan()); }
auto sub p638(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f638() { return p638(v_nan()); }
auto sub p639(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = string((map m.k, 1));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f639() { return p639(v_nan()); }
auto sub p640(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    foreach auto x in (((map m.k, 1), (map m.k, 1))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f640() { return p640(v_nan()); }
auto sub p641(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m.k, 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f641() { return p641(v_nan()); }
auto sub p642(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    hash<string, float> h = {"a": (map $1, (map m.k, 1)), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f642() { return p642(v_nan()); }
auto sub p643(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    list<float> h = ((map $1, (map m.k, 1)), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f643() { return p643(v_nan()); }
auto sub p644(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f644() { return p644(v_nan()); }
auto sub p645(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h = string((map $1, (map m.k, 1)));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f645() { return p645(v_nan()); }
auto sub p646(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    foreach auto x in (((map $1, (map m.k, 1)), (map $1, (map m.k, 1)))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f646() { return p646(v_nan()); }
auto sub p647(float b) {
    hash<string, float> m = {"k": b, "z": 2.5};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m.k, 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f647() { return p647(v_nan()); }
auto sub p648(float b) {
    hash<auto> m = {"k": b};
    hash<string, float> h = {"a": (map $1, m.k), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f648() { return p648(v_nan()); }
auto sub p649(float b) {
    hash<auto> m = {"k": b};
    list<float> h = ((map $1, m.k), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f649() { return p649(v_nan()); }
auto sub p650(float b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f650() { return p650(v_nan()); }
auto sub p651(float b) {
    hash<auto> m = {"k": b};
    auto h = string((map $1, m.k));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f651() { return p651(v_nan()); }
auto sub p652(float b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map $1, m.k), (map $1, m.k))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f652() { return p652(v_nan()); }
auto sub p653(float b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m.k), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f653() { return p653(v_nan()); }
auto sub p654(float b) {
    hash<auto> m = {"k": b};
    hash<string, float> h = {"a": (map m.k, 1), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f654() { return p654(v_nan()); }
auto sub p655(float b) {
    hash<auto> m = {"k": b};
    list<float> h = ((map m.k, 1), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f655() { return p655(v_nan()); }
auto sub p656(float b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f656() { return p656(v_nan()); }
auto sub p657(float b) {
    hash<auto> m = {"k": b};
    auto h = string((map m.k, 1));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f657() { return p657(v_nan()); }
auto sub p658(float b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map m.k, 1), (map m.k, 1))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f658() { return p658(v_nan()); }
auto sub p659(float b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m.k, 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f659() { return p659(v_nan()); }
auto sub p660(float b) {
    hash<auto> m = {"k": b};
    hash<string, float> h = {"a": (map $1, (map m.k, 1)), "b": 2.5};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f660() { return p660(v_nan()); }
auto sub p661(float b) {
    hash<auto> m = {"k": b};
    list<float> h = ((map $1, (map m.k, 1)), 2.5);
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f661() { return p661(v_nan()); }
auto sub p662(float b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f662() { return p662(v_nan()); }
auto sub p663(float b) {
    hash<auto> m = {"k": b};
    auto h = string((map $1, (map m.k, 1)));
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f663() { return p663(v_nan()); }
auto sub p664(float b) {
    hash<auto> m = {"k": b};
    auto h;
    foreach auto x in (((map $1, (map m.k, 1)), (map $1, (map m.k, 1)))) { h = x; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f664() { return p664(v_nan()); }
auto sub p665(float b) {
    hash<auto> m = {"k": b};
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m.k, 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m.k) + ", " + text(b);
}
auto sub f665() { return p665(v_nan()); }
auto sub p666(float b) {
    list<float> m = (b, 2.5);
    hash<string, float> h = {"a": (map $1, m[0]), "b": 2.5};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f666() { return p666(v_nan()); }
auto sub p667(float b) {
    list<float> m = (b, 2.5);
    list<float> h = ((map $1, m[0]), 2.5);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f667() { return p667(v_nan()); }
auto sub p668(float b) {
    list<float> m = (b, 2.5);
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f668() { return p668(v_nan()); }
auto sub p669(float b) {
    list<float> m = (b, 2.5);
    auto h = string((map $1, m[0]));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f669() { return p669(v_nan()); }
auto sub p670(float b) {
    list<float> m = (b, 2.5);
    auto h;
    foreach auto x in (((map $1, m[0]), (map $1, m[0]))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f670() { return p670(v_nan()); }
auto sub p671(float b) {
    list<float> m = (b, 2.5);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, m[0]), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f671() { return p671(v_nan()); }
auto sub p672(float b) {
    list<float> m = (b, 2.5);
    hash<string, float> h = {"a": (map m[0], 1), "b": 2.5};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f672() { return p672(v_nan()); }
auto sub p673(float b) {
    list<float> m = (b, 2.5);
    list<float> h = ((map m[0], 1), 2.5);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f673() { return p673(v_nan()); }
auto sub p674(float b) {
    list<float> m = (b, 2.5);
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f674() { return p674(v_nan()); }
auto sub p675(float b) {
    list<float> m = (b, 2.5);
    auto h = string((map m[0], 1));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f675() { return p675(v_nan()); }
auto sub p676(float b) {
    list<float> m = (b, 2.5);
    auto h;
    foreach auto x in (((map m[0], 1), (map m[0], 1))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f676() { return p676(v_nan()); }
auto sub p677(float b) {
    list<float> m = (b, 2.5);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map m[0], 1), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f677() { return p677(v_nan()); }
auto sub p678(float b) {
    list<float> m = (b, 2.5);
    hash<string, float> h = {"a": (map $1, (map m[0], 1)), "b": 2.5};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f678() { return p678(v_nan()); }
auto sub p679(float b) {
    list<float> m = (b, 2.5);
    list<float> h = ((map $1, (map m[0], 1)), 2.5);
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f679() { return p679(v_nan()); }
auto sub p680(float b) {
    list<float> m = (b, 2.5);
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f680() { return p680(v_nan()); }
auto sub p681(float b) {
    list<float> m = (b, 2.5);
    auto h = string((map $1, (map m[0], 1)));
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f681() { return p681(v_nan()); }
auto sub p682(float b) {
    list<float> m = (b, 2.5);
    auto h;
    foreach auto x in (((map $1, (map m[0], 1)), (map $1, (map m[0], 1)))) { h = x; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f682() { return p682(v_nan()); }
auto sub p683(float b) {
    list<float> m = (b, 2.5);
    auto h;
    for (int i = 0; i < 3; ++i) { hash<auto> g = {"a": (map $1, (map m[0], 1)), "b": i}; h = g.a; }
    return text(h) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f683() { return p683(v_nan()); }
auto sub p684(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    hash<string, bool> h = {"a": (map $1, m.k), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f684() { return p684(v_bool()); }
auto sub p685(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f685() { return p685(v_bool()); }
auto sub p686(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    hash<string, bool> h = {"a": (map m.k, 1), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f686() { return p686(v_bool()); }
auto sub p687(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f687() { return p687(v_bool()); }
auto sub p688(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    hash<string, bool> h = {"a": (map $1, (map m.k, 1)), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f688() { return p688(v_bool()); }
auto sub p689(bool b) {
    hash<string, bool> m = {"k": b, "z": False};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f689() { return p689(v_bool()); }
auto sub p690(bool b) {
    hash<auto> m = {"k": b};
    hash<string, bool> h = {"a": (map $1, m.k), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f690() { return p690(v_bool()); }
auto sub p691(bool b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f691() { return p691(v_bool()); }
auto sub p692(bool b) {
    hash<auto> m = {"k": b};
    hash<string, bool> h = {"a": (map m.k, 1), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f692() { return p692(v_bool()); }
auto sub p693(bool b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f693() { return p693(v_bool()); }
auto sub p694(bool b) {
    hash<auto> m = {"k": b};
    hash<string, bool> h = {"a": (map $1, (map m.k, 1)), "b": False};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f694() { return p694(v_bool()); }
auto sub p695(bool b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f695() { return p695(v_bool()); }
auto sub p696(bool b) {
    list<bool> m = (b, False);
    hash<string, bool> h = {"a": (map $1, m[0]), "b": False};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f696() { return p696(v_bool()); }
auto sub p697(bool b) {
    list<bool> m = (b, False);
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f697() { return p697(v_bool()); }
auto sub p698(bool b) {
    list<bool> m = (b, False);
    hash<string, bool> h = {"a": (map m[0], 1), "b": False};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f698() { return p698(v_bool()); }
auto sub p699(bool b) {
    list<bool> m = (b, False);
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f699() { return p699(v_bool()); }
auto sub p700(bool b) {
    list<bool> m = (b, False);
    hash<string, bool> h = {"a": (map $1, (map m[0], 1)), "b": False};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f700() { return p700(v_bool()); }
auto sub p701(bool b) {
    list<bool> m = (b, False);
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f701() { return p701(v_bool()); }
auto sub p702(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    hash<string, string> h = {"a": (map $1, m.k), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f702() { return p702(v_string()); }
auto sub p703(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f703() { return p703(v_string()); }
auto sub p704(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    hash<string, string> h = {"a": (map m.k, 1), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f704() { return p704(v_string()); }
auto sub p705(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f705() { return p705(v_string()); }
auto sub p706(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    hash<string, string> h = {"a": (map $1, (map m.k, 1)), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f706() { return p706(v_string()); }
auto sub p707(string b) {
    hash<string, string> m = {"k": b, "z": "x"};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f707() { return p707(v_string()); }
auto sub p708(string b) {
    hash<auto> m = {"k": b};
    hash<string, string> h = {"a": (map $1, m.k), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f708() { return p708(v_string()); }
auto sub p709(string b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, m.k), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f709() { return p709(v_string()); }
auto sub p710(string b) {
    hash<auto> m = {"k": b};
    hash<string, string> h = {"a": (map m.k, 1), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f710() { return p710(v_string()); }
auto sub p711(string b) {
    hash<auto> m = {"k": b};
    auto h = id(((map m.k, 1), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f711() { return p711(v_string()); }
auto sub p712(string b) {
    hash<auto> m = {"k": b};
    hash<string, string> h = {"a": (map $1, (map m.k, 1)), "b": "x"};
    return text(h.a) + ", " + text(m.k) + ", " + text(b);
}
auto sub f712() { return p712(v_string()); }
auto sub p713(string b) {
    hash<auto> m = {"k": b};
    auto h = id(((map $1, (map m.k, 1)), 3));
    return text(h[0]) + ", " + text(m.k) + ", " + text(b);
}
auto sub f713() { return p713(v_string()); }
auto sub p714(string b) {
    list<string> m = (b, "x");
    hash<string, string> h = {"a": (map $1, m[0]), "b": "x"};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f714() { return p714(v_string()); }
auto sub p715(string b) {
    list<string> m = (b, "x");
    auto h = id(((map $1, m[0]), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f715() { return p715(v_string()); }
auto sub p716(string b) {
    list<string> m = (b, "x");
    hash<string, string> h = {"a": (map m[0], 1), "b": "x"};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f716() { return p716(v_string()); }
auto sub p717(string b) {
    list<string> m = (b, "x");
    auto h = id(((map m[0], 1), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f717() { return p717(v_string()); }
auto sub p718(string b) {
    list<string> m = (b, "x");
    hash<string, string> h = {"a": (map $1, (map m[0], 1)), "b": "x"};
    return text(h.a) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f718() { return p718(v_string()); }
auto sub p719(string b) {
    list<string> m = (b, "x");
    auto h = id(((map $1, (map m[0], 1)), 3));
    return text(h[0]) + ", " + text(m[0]) + ", " + text(b);
}
auto sub f719() { return p719(v_string()); }
auto sub p720(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map b + 1, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f720() { return p720(v_int()); }
auto sub p721(int b) {
    float f = v_nan();
    list<auto> h = ((map b + 1, 1), (map b + 1, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f721() { return p721(v_int()); }
auto sub p722(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (map b + 1, 1), "b": i}; r += text(h.a) + text(h.b); }
    return r;
}
auto sub f722() { return p722(v_int()); }
auto sub p723(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map b * 2, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f723() { return p723(v_int()); }
auto sub p724(int b) {
    float f = v_nan();
    list<auto> h = ((map b * 2, 1), (map b * 2, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f724() { return p724(v_int()); }
auto sub p725(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (map b * 2, 1), "b": i}; r += text(h.a) + text(h.b); }
    return r;
}
auto sub f725() { return p725(v_int()); }
auto sub p726(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map -b, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f726() { return p726(v_int()); }
auto sub p727(int b) {
    float f = v_nan();
    list<auto> h = ((map -b, 1), (map -b, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f727() { return p727(v_int()); }
auto sub p728(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (map -b, 1), "b": i}; r += text(h.a) + text(h.b); }
    return r;
}
auto sub f728() { return p728(v_int()); }
auto sub p729(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map 1766550000000005, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f729() { return p729(v_int()); }
auto sub p730(int b) {
    float f = v_nan();
    list<auto> h = ((map 1766550000000005, 1), (map 1766550000000005, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f730() { return p730(v_int()); }
auto sub p731(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map 1766550000000005, 1), "b": i};
        r += text(h.a) + text(h.b);
    }
    return r;
}
auto sub f731() { return p731(v_int()); }
auto sub p732(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map b > 5 ? b + 1 : b + 2, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f732() { return p732(v_int()); }
auto sub p733(int b) {
    float f = v_nan();
    list<auto> h = ((map b > 5 ? b + 1 : b + 2, 1), (map b > 5 ? b + 1 : b + 2, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f733() { return p733(v_int()); }
auto sub p734(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map b > 5 ? b + 1 : b + 2, 1), "b": i};
        r += text(h.a) + text(h.b);
    }
    return r;
}
auto sub f734() { return p734(v_int()); }
auto sub p735(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map f + 1.0, 1), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f735() { return p735(v_int()); }
auto sub p736(int b) {
    float f = v_nan();
    list<auto> h = ((map f + 1.0, 1), (map f + 1.0, 1));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f736() { return p736(v_int()); }
auto sub p737(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (map f + 1.0, 1), "b": i}; r += text(h.a) + text(h.b); }
    return r;
}
auto sub f737() { return p737(v_int()); }
auto sub p738(int b) {
    float f = v_nan();
    hash<auto> h = {"a": (map $1 + 1, b), "b": 1};
    return text(h.a) + ", " + text(h.a);
}
auto sub f738() { return p738(v_int()); }
auto sub p739(int b) {
    float f = v_nan();
    list<auto> h = ((map $1 + 1, b), (map $1 + 1, b));
    return text(h[0]) + ", " + text(h[1]);
}
auto sub f739() { return p739(v_int()); }
auto sub p740(int b) {
    float f = v_nan();
    string r = "";
    for (int i = 0; i < 3; ++i) { hash<auto> h = {"a": (map $1 + 1, b), "b": i}; r += text(h.a) + text(h.b); }
    return r;
}
auto sub f740() { return p740(v_int()); }
auto sub p741(int b) {
    int c = b + 1;
    id(((map $1, c), 3));
    return c;
}
auto sub f741() { return p741(v_int()); }
auto sub p742(int b) {
    int c = b + 1;
    id({"a": (map $1, c)});
    return c;
}
auto sub f742() { return p742(v_int()); }
auto sub p743(int b) {
    int c = 1766550000000007;
    id(((map $1, c), 3));
    return c;
}
auto sub f743() { return p743(v_int()); }
auto sub p744(int b) {
    int c = b + 1;
    id(((map $1, (map c, 1)), 3));
    return c;
}
auto sub f744() { return p744(v_int()); }
auto sub p745(int b) {
    int c = b + 1;
    auto h = id({"a": (map $1, (map c, 1, True))});
    return text(h.a) + ", " + text(c);
}
auto sub f745() { return p745(v_int()); }

list<string> names = (
    "one member: map int variable",
    "one member: map int parameter",
    "two members: map int variable",
    "two members: map int parameter",
    "member and variable: map int variable",
    "member and variable: map int parameter",
    "same members: map int variable",
    "same members: map int parameter",
    "read twice: map int variable",
    "read twice: map int parameter",
    "returned: map int variable",
    "returned: map int parameter",
    "typed list: map int variable",
    "typed list: map int parameter",
    "list: map int variable",
    "list: map int parameter",
    "nested: map int variable",
    "nested: map int parameter",
    "no variable: map int variable",
    "no variable: map int parameter",
    "assigned in the literal: map int variable",
    "assigned in the literal: map int parameter",
    "removed in the literal: map int variable",
    "removed in the literal: map int parameter",
    "changed by reference: map int variable",
    "changed by reference: map int parameter",
    "last member: map int variable",
    "last member: map int parameter",
    "two members: map condition int variable",
    "returned: map condition int variable",
    "typed list: map condition int variable",
    "assigned in the literal: map condition int variable",
    "two members: select int variable",
    "returned: select int variable",
    "typed list: select int variable",
    "assigned in the literal: select int variable",
    "two members: fold int variable",
    "returned: fold int variable",
    "typed list: fold int variable",
    "assigned in the literal: fold int variable",
    "one member: map call int variable",
    "two members: map call int variable",
    "member and variable: map call int variable",
    "same members: map call int variable",
    "read twice: map call int variable",
    "returned: map call int variable",
    "typed list: map call int variable",
    "list: map call int variable",
    "nested: map call int variable",
    "no variable: map call int variable",
    "assigned in the literal: map call int variable",
    "removed in the literal: map call int variable",
    "changed by reference: map call int variable",
    "last member: map call int variable",
    "one member: map large variable",
    "one member: map large parameter",
    "two members: map large variable",
    "two members: map large parameter",
    "member and variable: map large variable",
    "member and variable: map large parameter",
    "same members: map large variable",
    "same members: map large parameter",
    "read twice: map large variable",
    "read twice: map large parameter",
    "returned: map large variable",
    "returned: map large parameter",
    "typed list: map large variable",
    "typed list: map large parameter",
    "list: map large variable",
    "list: map large parameter",
    "nested: map large variable",
    "nested: map large parameter",
    "no variable: map large variable",
    "no variable: map large parameter",
    "assigned in the literal: map large variable",
    "assigned in the literal: map large parameter",
    "removed in the literal: map large variable",
    "removed in the literal: map large parameter",
    "changed by reference: map large variable",
    "changed by reference: map large parameter",
    "last member: map large variable",
    "last member: map large parameter",
    "two members: map condition large variable",
    "returned: map condition large variable",
    "typed list: map condition large variable",
    "assigned in the literal: map condition large variable",
    "two members: select large variable",
    "returned: select large variable",
    "typed list: select large variable",
    "assigned in the literal: select large variable",
    "two members: fold large variable",
    "returned: fold large variable",
    "typed list: fold large variable",
    "assigned in the literal: fold large variable",
    "one member: map call large variable",
    "two members: map call large variable",
    "member and variable: map call large variable",
    "same members: map call large variable",
    "read twice: map call large variable",
    "returned: map call large variable",
    "typed list: map call large variable",
    "list: map call large variable",
    "nested: map call large variable",
    "no variable: map call large variable",
    "assigned in the literal: map call large variable",
    "removed in the literal: map call large variable",
    "changed by reference: map call large variable",
    "last member: map call large variable",
    "one member: map small variable",
    "one member: map small parameter",
    "two members: map small variable",
    "two members: map small parameter",
    "member and variable: map small variable",
    "member and variable: map small parameter",
    "same members: map small variable",
    "same members: map small parameter",
    "read twice: map small variable",
    "read twice: map small parameter",
    "returned: map small variable",
    "returned: map small parameter",
    "typed list: map small variable",
    "typed list: map small parameter",
    "list: map small variable",
    "list: map small parameter",
    "nested: map small variable",
    "nested: map small parameter",
    "no variable: map small variable",
    "no variable: map small parameter",
    "assigned in the literal: map small variable",
    "assigned in the literal: map small parameter",
    "removed in the literal: map small variable",
    "removed in the literal: map small parameter",
    "changed by reference: map small variable",
    "changed by reference: map small parameter",
    "last member: map small variable",
    "last member: map small parameter",
    "two members: map condition small variable",
    "returned: map condition small variable",
    "typed list: map condition small variable",
    "assigned in the literal: map condition small variable",
    "two members: select small variable",
    "returned: select small variable",
    "typed list: select small variable",
    "assigned in the literal: select small variable",
    "two members: fold small variable",
    "returned: fold small variable",
    "typed list: fold small variable",
    "assigned in the literal: fold small variable",
    "one member: map call small variable",
    "two members: map call small variable",
    "member and variable: map call small variable",
    "same members: map call small variable",
    "read twice: map call small variable",
    "returned: map call small variable",
    "typed list: map call small variable",
    "list: map call small variable",
    "nested: map call small variable",
    "no variable: map call small variable",
    "assigned in the literal: map call small variable",
    "removed in the literal: map call small variable",
    "changed by reference: map call small variable",
    "last member: map call small variable",
    "one member: map float variable",
    "one member: map float parameter",
    "two members: map float variable",
    "two members: map float parameter",
    "member and variable: map float variable",
    "member and variable: map float parameter",
    "same members: map float variable",
    "same members: map float parameter",
    "read twice: map float variable",
    "read twice: map float parameter",
    "returned: map float variable",
    "returned: map float parameter",
    "typed list: map float variable",
    "typed list: map float parameter",
    "list: map float variable",
    "list: map float parameter",
    "nested: map float variable",
    "nested: map float parameter",
    "no variable: map float variable",
    "no variable: map float parameter",
    "assigned in the literal: map float variable",
    "assigned in the literal: map float parameter",
    "removed in the literal: map float variable",
    "removed in the literal: map float parameter",
    "changed by reference: map float variable",
    "changed by reference: map float parameter",
    "last member: map float variable",
    "last member: map float parameter",
    "two members: map condition float variable",
    "returned: map condition float variable",
    "typed list: map condition float variable",
    "assigned in the literal: map condition float variable",
    "two members: select float variable",
    "returned: select float variable",
    "typed list: select float variable",
    "assigned in the literal: select float variable",
    "two members: fold float variable",
    "returned: fold float variable",
    "typed list: fold float variable",
    "assigned in the literal: fold float variable",
    "one member: map call float variable",
    "two members: map call float variable",
    "member and variable: map call float variable",
    "same members: map call float variable",
    "read twice: map call float variable",
    "returned: map call float variable",
    "typed list: map call float variable",
    "list: map call float variable",
    "nested: map call float variable",
    "no variable: map call float variable",
    "assigned in the literal: map call float variable",
    "removed in the literal: map call float variable",
    "changed by reference: map call float variable",
    "last member: map call float variable",
    "one member: map nan variable",
    "one member: map nan parameter",
    "two members: map nan variable",
    "two members: map nan parameter",
    "member and variable: map nan variable",
    "member and variable: map nan parameter",
    "same members: map nan variable",
    "same members: map nan parameter",
    "read twice: map nan variable",
    "read twice: map nan parameter",
    "returned: map nan variable",
    "returned: map nan parameter",
    "typed list: map nan variable",
    "typed list: map nan parameter",
    "list: map nan variable",
    "list: map nan parameter",
    "nested: map nan variable",
    "nested: map nan parameter",
    "no variable: map nan variable",
    "no variable: map nan parameter",
    "assigned in the literal: map nan variable",
    "assigned in the literal: map nan parameter",
    "removed in the literal: map nan variable",
    "removed in the literal: map nan parameter",
    "changed by reference: map nan variable",
    "changed by reference: map nan parameter",
    "last member: map nan variable",
    "last member: map nan parameter",
    "two members: map condition nan variable",
    "returned: map condition nan variable",
    "typed list: map condition nan variable",
    "assigned in the literal: map condition nan variable",
    "two members: select nan variable",
    "returned: select nan variable",
    "typed list: select nan variable",
    "assigned in the literal: select nan variable",
    "two members: fold nan variable",
    "returned: fold nan variable",
    "typed list: fold nan variable",
    "assigned in the literal: fold nan variable",
    "one member: map call nan variable",
    "two members: map call nan variable",
    "member and variable: map call nan variable",
    "same members: map call nan variable",
    "read twice: map call nan variable",
    "returned: map call nan variable",
    "typed list: map call nan variable",
    "list: map call nan variable",
    "nested: map call nan variable",
    "no variable: map call nan variable",
    "assigned in the literal: map call nan variable",
    "removed in the literal: map call nan variable",
    "changed by reference: map call nan variable",
    "last member: map call nan variable",
    "one member: map bool variable",
    "one member: map bool parameter",
    "two members: map bool variable",
    "two members: map bool parameter",
    "member and variable: map bool variable",
    "member and variable: map bool parameter",
    "same members: map bool variable",
    "same members: map bool parameter",
    "read twice: map bool variable",
    "read twice: map bool parameter",
    "returned: map bool variable",
    "returned: map bool parameter",
    "typed list: map bool variable",
    "typed list: map bool parameter",
    "list: map bool variable",
    "list: map bool parameter",
    "nested: map bool variable",
    "nested: map bool parameter",
    "no variable: map bool variable",
    "no variable: map bool parameter",
    "assigned in the literal: map bool variable",
    "assigned in the literal: map bool parameter",
    "removed in the literal: map bool variable",
    "removed in the literal: map bool parameter",
    "changed by reference: map bool variable",
    "changed by reference: map bool parameter",
    "last member: map bool variable",
    "last member: map bool parameter",
    "two members: map condition bool variable",
    "returned: map condition bool variable",
    "typed list: map condition bool variable",
    "assigned in the literal: map condition bool variable",
    "two members: select bool variable",
    "returned: select bool variable",
    "typed list: select bool variable",
    "assigned in the literal: select bool variable",
    "two members: fold bool variable",
    "returned: fold bool variable",
    "typed list: fold bool variable",
    "assigned in the literal: fold bool variable",
    "one member: map call bool variable",
    "two members: map call bool variable",
    "member and variable: map call bool variable",
    "same members: map call bool variable",
    "read twice: map call bool variable",
    "returned: map call bool variable",
    "typed list: map call bool variable",
    "list: map call bool variable",
    "nested: map call bool variable",
    "no variable: map call bool variable",
    "assigned in the literal: map call bool variable",
    "removed in the literal: map call bool variable",
    "changed by reference: map call bool variable",
    "last member: map call bool variable",
    "one member: map string variable",
    "one member: map string parameter",
    "two members: map string variable",
    "two members: map string parameter",
    "member and variable: map string variable",
    "member and variable: map string parameter",
    "same members: map string variable",
    "same members: map string parameter",
    "read twice: map string variable",
    "read twice: map string parameter",
    "returned: map string variable",
    "returned: map string parameter",
    "typed list: map string variable",
    "typed list: map string parameter",
    "list: map string variable",
    "list: map string parameter",
    "nested: map string variable",
    "nested: map string parameter",
    "no variable: map string variable",
    "no variable: map string parameter",
    "assigned in the literal: map string variable",
    "assigned in the literal: map string parameter",
    "removed in the literal: map string variable",
    "removed in the literal: map string parameter",
    "changed by reference: map string variable",
    "changed by reference: map string parameter",
    "last member: map string variable",
    "last member: map string parameter",
    "two members: map condition string variable",
    "returned: map condition string variable",
    "typed list: map condition string variable",
    "assigned in the literal: map condition string variable",
    "two members: select string variable",
    "returned: select string variable",
    "typed list: select string variable",
    "assigned in the literal: select string variable",
    "two members: fold string variable",
    "returned: fold string variable",
    "typed list: fold string variable",
    "assigned in the literal: fold string variable",
    "one member: map call string variable",
    "two members: map call string variable",
    "member and variable: map call string variable",
    "same members: map call string variable",
    "read twice: map call string variable",
    "returned: map call string variable",
    "typed list: map call string variable",
    "list: map call string variable",
    "nested: map call string variable",
    "no variable: map call string variable",
    "assigned in the literal: map call string variable",
    "removed in the literal: map call string variable",
    "changed by reference: map call string variable",
    "last member: map call string variable",
    "one member: map date variable",
    "one member: map date parameter",
    "two members: map date variable",
    "two members: map date parameter",
    "member and variable: map date variable",
    "member and variable: map date parameter",
    "same members: map date variable",
    "same members: map date parameter",
    "read twice: map date variable",
    "read twice: map date parameter",
    "returned: map date variable",
    "returned: map date parameter",
    "typed list: map date variable",
    "typed list: map date parameter",
    "list: map date variable",
    "list: map date parameter",
    "nested: map date variable",
    "nested: map date parameter",
    "no variable: map date variable",
    "no variable: map date parameter",
    "assigned in the literal: map date variable",
    "assigned in the literal: map date parameter",
    "removed in the literal: map date variable",
    "removed in the literal: map date parameter",
    "changed by reference: map date variable",
    "changed by reference: map date parameter",
    "last member: map date variable",
    "last member: map date parameter",
    "two members: map condition date variable",
    "returned: map condition date variable",
    "typed list: map condition date variable",
    "assigned in the literal: map condition date variable",
    "two members: select date variable",
    "returned: select date variable",
    "typed list: select date variable",
    "assigned in the literal: select date variable",
    "two members: fold date variable",
    "returned: fold date variable",
    "typed list: fold date variable",
    "assigned in the literal: fold date variable",
    "one member: map call date variable",
    "two members: map call date variable",
    "member and variable: map call date variable",
    "same members: map call date variable",
    "read twice: map call date variable",
    "returned: map call date variable",
    "typed list: map call date variable",
    "list: map call date variable",
    "nested: map call date variable",
    "no variable: map call date variable",
    "assigned in the literal: map call date variable",
    "removed in the literal: map call date variable",
    "changed by reference: map call date variable",
    "last member: map call date variable",
    "one member: map hash variable",
    "one member: map hash parameter",
    "two members: map hash variable",
    "two members: map hash parameter",
    "member and variable: map hash variable",
    "member and variable: map hash parameter",
    "same members: map hash variable",
    "same members: map hash parameter",
    "read twice: map hash variable",
    "read twice: map hash parameter",
    "returned: map hash variable",
    "returned: map hash parameter",
    "typed list: map hash variable",
    "typed list: map hash parameter",
    "list: map hash variable",
    "list: map hash parameter",
    "nested: map hash variable",
    "nested: map hash parameter",
    "no variable: map hash variable",
    "no variable: map hash parameter",
    "assigned in the literal: map hash variable",
    "assigned in the literal: map hash parameter",
    "removed in the literal: map hash variable",
    "removed in the literal: map hash parameter",
    "changed by reference: map hash variable",
    "changed by reference: map hash parameter",
    "last member: map hash variable",
    "last member: map hash parameter",
    "two members: map condition hash variable",
    "returned: map condition hash variable",
    "typed list: map condition hash variable",
    "assigned in the literal: map condition hash variable",
    "two members: select hash variable",
    "returned: select hash variable",
    "typed list: select hash variable",
    "assigned in the literal: select hash variable",
    "two members: fold hash variable",
    "returned: fold hash variable",
    "typed list: fold hash variable",
    "assigned in the literal: fold hash variable",
    "one member: map call hash variable",
    "two members: map call hash variable",
    "member and variable: map call hash variable",
    "same members: map call hash variable",
    "read twice: map call hash variable",
    "returned: map call hash variable",
    "typed list: map call hash variable",
    "list: map call hash variable",
    "nested: map call hash variable",
    "no variable: map call hash variable",
    "assigned in the literal: map call hash variable",
    "removed in the literal: map call hash variable",
    "changed by reference: map call hash variable",
    "last member: map call hash variable",
    "one member: map item variable",
    "one member: map item parameter",
    "two members: map item variable",
    "two members: map item parameter",
    "member and variable: map item variable",
    "member and variable: map item parameter",
    "same members: map item variable",
    "same members: map item parameter",
    "read twice: map item variable",
    "read twice: map item parameter",
    "returned: map item variable",
    "returned: map item parameter",
    "typed list: map item variable",
    "typed list: map item parameter",
    "list: map item variable",
    "list: map item parameter",
    "nested: map item variable",
    "nested: map item parameter",
    "no variable: map item variable",
    "no variable: map item parameter",
    "assigned in the literal: map item variable",
    "assigned in the literal: map item parameter",
    "removed in the literal: map item variable",
    "removed in the literal: map item parameter",
    "changed by reference: map item variable",
    "changed by reference: map item parameter",
    "last member: map item variable",
    "last member: map item parameter",
    "two members: map condition item variable",
    "returned: map condition item variable",
    "typed list: map condition item variable",
    "assigned in the literal: map condition item variable",
    "two members: select item variable",
    "returned: select item variable",
    "typed list: select item variable",
    "assigned in the literal: select item variable",
    "two members: fold item variable",
    "returned: fold item variable",
    "typed list: fold item variable",
    "assigned in the literal: fold item variable",
    "one member: map call item variable",
    "two members: map call item variable",
    "member and variable: map call item variable",
    "same members: map call item variable",
    "read twice: map call item variable",
    "returned: map call item variable",
    "typed list: map call item variable",
    "list: map call item variable",
    "nested: map call item variable",
    "no variable: map call item variable",
    "assigned in the literal: map call item variable",
    "removed in the literal: map call item variable",
    "changed by reference: map call item variable",
    "last member: map call item variable",
    "in a hash: map $1 of a member int",
    "in a list: map $1 of a member int",
    "in an argument: map $1 of a member int",
    "converted: map $1 of a member int",
    "in foreach: map $1 of a member int",
    "in a loop: map $1 of a member int",
    "in a hash: map member of a member int",
    "in a list: map member of a member int",
    "in an argument: map member of a member int",
    "converted: map member of a member int",
    "in foreach: map member of a member int",
    "in a loop: map member of a member int",
    "in a hash: chain of a member int",
    "in a list: chain of a member int",
    "in an argument: chain of a member int",
    "converted: chain of a member int",
    "in foreach: chain of a member int",
    "in a loop: chain of a member int",
    "in a hash: map $1 of a untyped member int",
    "in a list: map $1 of a untyped member int",
    "in an argument: map $1 of a untyped member int",
    "converted: map $1 of a untyped member int",
    "in foreach: map $1 of a untyped member int",
    "in a loop: map $1 of a untyped member int",
    "in a hash: map member of a untyped member int",
    "in a list: map member of a untyped member int",
    "in an argument: map member of a untyped member int",
    "converted: map member of a untyped member int",
    "in foreach: map member of a untyped member int",
    "in a loop: map member of a untyped member int",
    "in a hash: chain of a untyped member int",
    "in a list: chain of a untyped member int",
    "in an argument: chain of a untyped member int",
    "converted: chain of a untyped member int",
    "in foreach: chain of a untyped member int",
    "in a loop: chain of a untyped member int",
    "in a hash: map $1 of a element int",
    "in a list: map $1 of a element int",
    "in an argument: map $1 of a element int",
    "converted: map $1 of a element int",
    "in foreach: map $1 of a element int",
    "in a loop: map $1 of a element int",
    "in a hash: map member of a element int",
    "in a list: map member of a element int",
    "in an argument: map member of a element int",
    "converted: map member of a element int",
    "in foreach: map member of a element int",
    "in a loop: map member of a element int",
    "in a hash: chain of a element int",
    "in a list: chain of a element int",
    "in an argument: chain of a element int",
    "converted: chain of a element int",
    "in foreach: chain of a element int",
    "in a loop: chain of a element int",
    "in a hash: map $1 of a member large",
    "in an argument: map $1 of a member large",
    "in a hash: map member of a member large",
    "in an argument: map member of a member large",
    "in a hash: chain of a member large",
    "in an argument: chain of a member large",
    "in a hash: map $1 of a untyped member large",
    "in an argument: map $1 of a untyped member large",
    "in a hash: map member of a untyped member large",
    "in an argument: map member of a untyped member large",
    "in a hash: chain of a untyped member large",
    "in an argument: chain of a untyped member large",
    "in a hash: map $1 of a element large",
    "in an argument: map $1 of a element large",
    "in a hash: map member of a element large",
    "in an argument: map member of a element large",
    "in a hash: chain of a element large",
    "in an argument: chain of a element large",
    "in a hash: map $1 of a member small",
    "in an argument: map $1 of a member small",
    "in a hash: map member of a member small",
    "in an argument: map member of a member small",
    "in a hash: chain of a member small",
    "in an argument: chain of a member small",
    "in a hash: map $1 of a untyped member small",
    "in an argument: map $1 of a untyped member small",
    "in a hash: map member of a untyped member small",
    "in an argument: map member of a untyped member small",
    "in a hash: chain of a untyped member small",
    "in an argument: chain of a untyped member small",
    "in a hash: map $1 of a element small",
    "in an argument: map $1 of a element small",
    "in a hash: map member of a element small",
    "in an argument: map member of a element small",
    "in a hash: chain of a element small",
    "in an argument: chain of a element small",
    "in a hash: map $1 of a member nan",
    "in a list: map $1 of a member nan",
    "in an argument: map $1 of a member nan",
    "converted: map $1 of a member nan",
    "in foreach: map $1 of a member nan",
    "in a loop: map $1 of a member nan",
    "in a hash: map member of a member nan",
    "in a list: map member of a member nan",
    "in an argument: map member of a member nan",
    "converted: map member of a member nan",
    "in foreach: map member of a member nan",
    "in a loop: map member of a member nan",
    "in a hash: chain of a member nan",
    "in a list: chain of a member nan",
    "in an argument: chain of a member nan",
    "converted: chain of a member nan",
    "in foreach: chain of a member nan",
    "in a loop: chain of a member nan",
    "in a hash: map $1 of a untyped member nan",
    "in a list: map $1 of a untyped member nan",
    "in an argument: map $1 of a untyped member nan",
    "converted: map $1 of a untyped member nan",
    "in foreach: map $1 of a untyped member nan",
    "in a loop: map $1 of a untyped member nan",
    "in a hash: map member of a untyped member nan",
    "in a list: map member of a untyped member nan",
    "in an argument: map member of a untyped member nan",
    "converted: map member of a untyped member nan",
    "in foreach: map member of a untyped member nan",
    "in a loop: map member of a untyped member nan",
    "in a hash: chain of a untyped member nan",
    "in a list: chain of a untyped member nan",
    "in an argument: chain of a untyped member nan",
    "converted: chain of a untyped member nan",
    "in foreach: chain of a untyped member nan",
    "in a loop: chain of a untyped member nan",
    "in a hash: map $1 of a element nan",
    "in a list: map $1 of a element nan",
    "in an argument: map $1 of a element nan",
    "converted: map $1 of a element nan",
    "in foreach: map $1 of a element nan",
    "in a loop: map $1 of a element nan",
    "in a hash: map member of a element nan",
    "in a list: map member of a element nan",
    "in an argument: map member of a element nan",
    "converted: map member of a element nan",
    "in foreach: map member of a element nan",
    "in a loop: map member of a element nan",
    "in a hash: chain of a element nan",
    "in a list: chain of a element nan",
    "in an argument: chain of a element nan",
    "converted: chain of a element nan",
    "in foreach: chain of a element nan",
    "in a loop: chain of a element nan",
    "in a hash: map $1 of a member bool",
    "in an argument: map $1 of a member bool",
    "in a hash: map member of a member bool",
    "in an argument: map member of a member bool",
    "in a hash: chain of a member bool",
    "in an argument: chain of a member bool",
    "in a hash: map $1 of a untyped member bool",
    "in an argument: map $1 of a untyped member bool",
    "in a hash: map member of a untyped member bool",
    "in an argument: map member of a untyped member bool",
    "in a hash: chain of a untyped member bool",
    "in an argument: chain of a untyped member bool",
    "in a hash: map $1 of a element bool",
    "in an argument: map $1 of a element bool",
    "in a hash: map member of a element bool",
    "in an argument: map member of a element bool",
    "in a hash: chain of a element bool",
    "in an argument: chain of a element bool",
    "in a hash: map $1 of a member string",
    "in an argument: map $1 of a member string",
    "in a hash: map member of a member string",
    "in an argument: map member of a member string",
    "in a hash: chain of a member string",
    "in an argument: chain of a member string",
    "in a hash: map $1 of a untyped member string",
    "in an argument: map $1 of a untyped member string",
    "in a hash: map member of a untyped member string",
    "in an argument: map member of a untyped member string",
    "in a hash: chain of a untyped member string",
    "in an argument: chain of a untyped member string",
    "in a hash: map $1 of a element string",
    "in an argument: map $1 of a element string",
    "in a hash: map member of a element string",
    "in an argument: map member of a element string",
    "in a hash: chain of a element string",
    "in an argument: chain of a element string",
    "in a hash: computed sum",
    "in a list: computed sum",
    "in a loop: computed sum",
    "in a hash: computed product",
    "in a list: computed product",
    "in a loop: computed product",
    "in a hash: computed negated",
    "in a list: computed negated",
    "in a loop: computed negated",
    "in a hash: computed constant",
    "in a list: computed constant",
    "in a loop: computed constant",
    "in a hash: computed conditional",
    "in a list: computed conditional",
    "in a loop: computed conditional",
    "in a hash: computed float sum",
    "in a list: computed float sum",
    "in a loop: computed float sum",
    "in a hash: computed source plus one",
    "in a list: computed source plus one",
    "in a loop: computed source plus one",
    "computed variable",
    "computed variable in a hash argument",
    "constant variable",
    "chain over a computed variable",
    "chain with a condition over a computed variable",
);

# each function runs often enough to change the tier; the results that it gave, in their order
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < names.size(); ++i) {
    list<string> results = ();
    for (int r = 0; r < rounds; ++r) {
        string s;
        try {
            s = text(call_function("f" + i));
        } catch (hash<ExceptionInfo> ex) {
            s = ex.err;
        }
        if (results.last() != s) {
            results += s;
        }
    }
    printf("%s: %s\n", names[i], results.join("; "));
}
