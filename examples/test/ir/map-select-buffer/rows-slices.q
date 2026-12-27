#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a slice of a buffer as the source of map and select, written in each way, beside slices of other values and variables
# that hold a slice; map-select-buffer.qtest runs it in every execution mode, where the output must be that of the AST
# interpreter

%modern
%disable-all-warnings

our int calls = 0;
our auto gb = au();

class Holder {
    public {
        buffer<int64> b = ti();
    }
}

buffer<int64> sub ti() { return new buffer<int64>((5, 6, 7, 8)); }
*buffer<int64> sub oi() { return new buffer<int64>((5, 6, 7, 8)); }
auto sub au() { return new buffer<int64>((5, 6, 7, 8)); }
auto sub f(auto v) { ++calls; return v; }
bool sub yes(auto v) { ++calls; return True; }
auto sub fail() { throw "FAILED"; }
string sub p_buffer(buffer<int64> x) { return "buffer: " + text(x); }
string sub p_optional(*buffer<int64> x) { return "optional: " + text(x); }
string sub p_string(string x) { return "string: " + x; }

# the text of a value with the elements of a buffer or a list
string sub text(auto v) {
    if (v.typeCode() == NT_HASH) {
        return "{" + (map $1.key + ": " + text($1.value), v.pairIterator()).join(", ") + "}";
    }
    if (v.type() != "buffer" && v.typeCode() != NT_LIST) {
        return sprintf("%y", v);
    }
    list<string> l = ();
    foreach auto x in (v) {
        l += text(x);
    }
    return v.type() + "(" + l.join(", ") + ")";
}

auto sub f0() { auto b = au(); map f($1), b[0..2]; return calls; }
auto sub f1() { map f($1), au()[0..2]; return calls; }
auto sub f2() { auto b = au(); map f($1), (b[0..2]); return calls; }
auto sub f3() { auto b = au(); map f($1), b[0..3][0..2]; return calls; }
auto sub f4() { auto b = au(); map f($1), b[1..]; return calls; }
auto sub f5() { hash<auto> h = {"b": au()}; map f($1), h.b[0..2]; return calls; }
auto sub f6() { map f($1), gb[0..2]; return calls; }
auto sub f7() { auto x = au(); reference<auto> b = \x; map f($1), b[0..2]; return calls; }
auto sub f8() { list<int> b = (5, 6, 7, 8); map f($1), b[0..2]; return calls; }
auto sub f9() { auto b = (5, 6, 7, 8); map f($1), b[0..2]; return calls; }
auto sub f10() { string b = "5678"; map f($1), b[0..2]; return calls; }
auto sub f11() { auto x = au(); auto b = x[0..2]; map f($1), b; return calls; }
auto sub f12() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; map f($1), b; return calls; }
auto sub f13() { buffer<int64> b = ti(); map f($1), b[0..2], yes($1); return calls; }
auto sub f14() { *buffer<int64> b = oi(); map f($1), b[0..2], yes($1); return calls; }
auto sub f15() { auto b = au(); map f($1), b[0..2], yes($1); return calls; }
auto sub f16() { map f($1), ti()[0..2], yes($1); return calls; }
auto sub f17() { map f($1), au()[0..2], yes($1); return calls; }
auto sub f18() { auto b = au(); map f($1), (b[0..2]), yes($1); return calls; }
auto sub f19() { auto b = au(); map f($1), b[0..3][0..2], yes($1); return calls; }
auto sub f20() { auto b = au(); map f($1), b[1..], yes($1); return calls; }
auto sub f21() { Holder o(); map f($1), o.b[0..2], yes($1); return calls; }
auto sub f22() { hash<auto> h = {"b": au()}; map f($1), h.b[0..2], yes($1); return calls; }
auto sub f23() { map f($1), gb[0..2], yes($1); return calls; }
auto sub f24() { auto x = au(); reference<auto> b = \x; map f($1), b[0..2], yes($1); return calls; }
auto sub f25() { list<int> b = (5, 6, 7, 8); map f($1), b[0..2], yes($1); return calls; }
auto sub f26() { auto b = (5, 6, 7, 8); map f($1), b[0..2], yes($1); return calls; }
auto sub f27() { string b = "5678"; map f($1), b[0..2], yes($1); return calls; }
auto sub f28() { auto x = au(); auto b = x[0..2]; map f($1), b, yes($1); return calls; }
auto sub f29() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; map f($1), b, yes($1); return calls; }
auto sub f30() { buffer<int64> b = ti(); auto v = select b[0..2], yes($1); return calls; }
auto sub f31() { *buffer<int64> b = oi(); auto v = select b[0..2], yes($1); return calls; }
auto sub f32() { auto b = au(); auto v = select b[0..2], yes($1); return calls; }
auto sub f33() { auto v = select ti()[0..2], yes($1); return calls; }
auto sub f34() { auto v = select au()[0..2], yes($1); return calls; }
auto sub f35() { auto b = au(); auto v = select (b[0..2]), yes($1); return calls; }
auto sub f36() { auto b = au(); auto v = select b[0..3][0..2], yes($1); return calls; }
auto sub f37() { auto b = au(); auto v = select b[1..], yes($1); return calls; }
auto sub f38() { Holder o(); auto v = select o.b[0..2], yes($1); return calls; }
auto sub f39() { hash<auto> h = {"b": au()}; auto v = select h.b[0..2], yes($1); return calls; }
auto sub f40() { auto v = select gb[0..2], yes($1); return calls; }
auto sub f41() { auto x = au(); reference<auto> b = \x; auto v = select b[0..2], yes($1); return calls; }
auto sub f42() { list<int> b = (5, 6, 7, 8); auto v = select b[0..2], yes($1); return calls; }
auto sub f43() { auto b = (5, 6, 7, 8); auto v = select b[0..2], yes($1); return calls; }
auto sub f44() { string b = "5678"; auto v = select b[0..2], yes($1); return calls; }
auto sub f45() { auto x = au(); auto b = x[0..2]; auto v = select b, yes($1); return calls; }
auto sub f46() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; auto v = select b, yes($1); return calls; }
auto sub f47() { buffer<int64> b = ti(); return foldl $1 - $2, (select b[0..2], True); }
auto sub f48() { *buffer<int64> b = oi(); return foldl $1 - $2, (select b[0..2], True); }
auto sub f49() { auto b = au(); return foldl $1 - $2, (select b[0..2], True); }
auto sub f50() { return foldl $1 - $2, (select ti()[0..2], True); }
auto sub f51() { return foldl $1 - $2, (select au()[0..2], True); }
auto sub f52() { auto b = au(); return foldl $1 - $2, (select (b[0..2]), True); }
auto sub f53() { auto b = au(); return foldl $1 - $2, (select b[0..3][0..2], True); }
auto sub f54() { auto b = au(); return foldl $1 - $2, (select b[1..], True); }
auto sub f55() { Holder o(); return foldl $1 - $2, (select o.b[0..2], True); }
auto sub f56() { hash<auto> h = {"b": au()}; return foldl $1 - $2, (select h.b[0..2], True); }
auto sub f57() { return foldl $1 - $2, (select gb[0..2], True); }
auto sub f58() { auto x = au(); reference<auto> b = \x; return foldl $1 - $2, (select b[0..2], True); }
auto sub f59() { list<int> b = (5, 6, 7, 8); return foldl $1 - $2, (select b[0..2], True); }
auto sub f60() { auto b = (5, 6, 7, 8); return foldl $1 - $2, (select b[0..2], True); }
auto sub f61() { string b = "5678"; return foldl $1 - $2, (select b[0..2], True); }
auto sub f62() { auto x = au(); auto b = x[0..2]; return foldl $1 - $2, (select b, True); }
auto sub f63() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return foldl $1 - $2, (select b, True); }
auto sub f64() { buffer<int64> b = ti(); return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f65() { *buffer<int64> b = oi(); return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f66() { auto b = au(); return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f67() { return foldl $1 - $2, (map f($1), ti()[0..2]); }
auto sub f68() { return foldl $1 - $2, (map f($1), au()[0..2]); }
auto sub f69() { auto b = au(); return foldl $1 - $2, (map f($1), (b[0..2])); }
auto sub f70() { auto b = au(); return foldl $1 - $2, (map f($1), b[0..3][0..2]); }
auto sub f71() { auto b = au(); return foldl $1 - $2, (map f($1), b[1..]); }
auto sub f72() { Holder o(); return foldl $1 - $2, (map f($1), o.b[0..2]); }
auto sub f73() { hash<auto> h = {"b": au()}; return foldl $1 - $2, (map f($1), h.b[0..2]); }
auto sub f74() { return foldl $1 - $2, (map f($1), gb[0..2]); }
auto sub f75() { auto x = au(); reference<auto> b = \x; return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f76() { list<int> b = (5, 6, 7, 8); return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f77() { auto b = (5, 6, 7, 8); return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f78() { string b = "5678"; return foldl $1 - $2, (map f($1), b[0..2]); }
auto sub f79() { auto x = au(); auto b = x[0..2]; return foldl $1 - $2, (map f($1), b); }
auto sub f80() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return foldl $1 - $2, (map f($1), b); }
auto sub f81() { buffer<int64> b = ti(); return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f82() { *buffer<int64> b = oi(); return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f83() { auto b = au(); return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f84() { return foldl $1 - $2, (map f($1), ti()[0..2], True); }
auto sub f85() { return foldl $1 - $2, (map f($1), au()[0..2], True); }
auto sub f86() { auto b = au(); return foldl $1 - $2, (map f($1), (b[0..2]), True); }
auto sub f87() { auto b = au(); return foldl $1 - $2, (map f($1), b[0..3][0..2], True); }
auto sub f88() { auto b = au(); return foldl $1 - $2, (map f($1), b[1..], True); }
auto sub f89() { Holder o(); return foldl $1 - $2, (map f($1), o.b[0..2], True); }
auto sub f90() { hash<auto> h = {"b": au()}; return foldl $1 - $2, (map f($1), h.b[0..2], True); }
auto sub f91() { return foldl $1 - $2, (map f($1), gb[0..2], True); }
auto sub f92() { auto x = au(); reference<auto> b = \x; return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f93() { list<int> b = (5, 6, 7, 8); return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f94() { auto b = (5, 6, 7, 8); return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f95() { string b = "5678"; return foldl $1 - $2, (map f($1), b[0..2], True); }
auto sub f96() { auto x = au(); auto b = x[0..2]; return foldl $1 - $2, (map f($1), b, True); }
auto sub f97() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return foldl $1 - $2, (map f($1), b, True); }
auto sub f98() { list<int> b = (5, 6, 7, 8); return foldr $1 - $2, (select b[0..2], True); }
auto sub f99() { auto b = (5, 6, 7, 8); return foldr $1 - $2, (select b[0..2], True); }
auto sub f100() { string b = "5678"; return foldr $1 - $2, (select b[0..2], True); }
auto sub f101() { auto x = au(); auto b = x[0..2]; return foldr $1 - $2, (select b, True); }
auto sub f102() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return foldr $1 - $2, (select b, True); }
auto sub f103() { buffer<int64> b = ti(); return first True, (select b[0..2], yes($1)); }
auto sub f104() { *buffer<int64> b = oi(); return first True, (select b[0..2], yes($1)); }
auto sub f105() { auto b = au(); return first True, (select b[0..2], yes($1)); }
auto sub f106() { return first True, (select ti()[0..2], yes($1)); }
auto sub f107() { return first True, (select au()[0..2], yes($1)); }
auto sub f108() { auto b = au(); return first True, (select (b[0..2]), yes($1)); }
auto sub f109() { auto b = au(); return first True, (select b[0..3][0..2], yes($1)); }
auto sub f110() { auto b = au(); return first True, (select b[1..], yes($1)); }
auto sub f111() { Holder o(); return first True, (select o.b[0..2], yes($1)); }
auto sub f112() { hash<auto> h = {"b": au()}; return first True, (select h.b[0..2], yes($1)); }
auto sub f113() { return first True, (select gb[0..2], yes($1)); }
auto sub f114() { auto x = au(); reference<auto> b = \x; return first True, (select b[0..2], yes($1)); }
auto sub f115() { list<int> b = (5, 6, 7, 8); return first True, (select b[0..2], yes($1)); }
auto sub f116() { auto b = (5, 6, 7, 8); return first True, (select b[0..2], yes($1)); }
auto sub f117() { string b = "5678"; return first True, (select b[0..2], yes($1)); }
auto sub f118() { auto x = au(); auto b = x[0..2]; return first True, (select b, yes($1)); }
auto sub f119() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return first True, (select b, yes($1)); }
auto sub f120() { buffer<int64> b = ti(); return first True, (map f($1), b[0..2]); }
auto sub f121() { *buffer<int64> b = oi(); return first True, (map f($1), b[0..2]); }
auto sub f122() { auto b = au(); return first True, (map f($1), b[0..2]); }
auto sub f123() { return first True, (map f($1), ti()[0..2]); }
auto sub f124() { return first True, (map f($1), au()[0..2]); }
auto sub f125() { auto b = au(); return first True, (map f($1), (b[0..2])); }
auto sub f126() { auto b = au(); return first True, (map f($1), b[0..3][0..2]); }
auto sub f127() { auto b = au(); return first True, (map f($1), b[1..]); }
auto sub f128() { Holder o(); return first True, (map f($1), o.b[0..2]); }
auto sub f129() { hash<auto> h = {"b": au()}; return first True, (map f($1), h.b[0..2]); }
auto sub f130() { return first True, (map f($1), gb[0..2]); }
auto sub f131() { auto x = au(); reference<auto> b = \x; return first True, (map f($1), b[0..2]); }
auto sub f132() { list<int> b = (5, 6, 7, 8); return first True, (map f($1), b[0..2]); }
auto sub f133() { auto b = (5, 6, 7, 8); return first True, (map f($1), b[0..2]); }
auto sub f134() { string b = "5678"; return first True, (map f($1), b[0..2]); }
auto sub f135() { auto x = au(); auto b = x[0..2]; return first True, (map f($1), b); }
auto sub f136() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return first True, (map f($1), b); }
auto sub f137() { buffer<int64> b = ti(); return first True, (map f($1), b[0..2], True); }
auto sub f138() { *buffer<int64> b = oi(); return first True, (map f($1), b[0..2], True); }
auto sub f139() { auto b = au(); return first True, (map f($1), b[0..2], True); }
auto sub f140() { return first True, (map f($1), ti()[0..2], True); }
auto sub f141() { return first True, (map f($1), au()[0..2], True); }
auto sub f142() { auto b = au(); return first True, (map f($1), (b[0..2]), True); }
auto sub f143() { auto b = au(); return first True, (map f($1), b[0..3][0..2], True); }
auto sub f144() { auto b = au(); return first True, (map f($1), b[1..], True); }
auto sub f145() { Holder o(); return first True, (map f($1), o.b[0..2], True); }
auto sub f146() { hash<auto> h = {"b": au()}; return first True, (map f($1), h.b[0..2], True); }
auto sub f147() { return first True, (map f($1), gb[0..2], True); }
auto sub f148() { auto x = au(); reference<auto> b = \x; return first True, (map f($1), b[0..2], True); }
auto sub f149() { list<int> b = (5, 6, 7, 8); return first True, (map f($1), b[0..2], True); }
auto sub f150() { auto b = (5, 6, 7, 8); return first True, (map f($1), b[0..2], True); }
auto sub f151() { string b = "5678"; return first True, (map f($1), b[0..2], True); }
auto sub f152() { auto x = au(); auto b = x[0..2]; return first True, (map f($1), b, True); }
auto sub f153() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return first True, (map f($1), b, True); }
auto sub f154() { buffer<int64> b = ti(); return take 2, (map f($1), b[0..2], True); }
auto sub f155() { *buffer<int64> b = oi(); return take 2, (map f($1), b[0..2], True); }
auto sub f156() { auto b = au(); return take 2, (map f($1), b[0..2], True); }
auto sub f157() { return take 2, (map f($1), ti()[0..2], True); }
auto sub f158() { return take 2, (map f($1), au()[0..2], True); }
auto sub f159() { auto b = au(); return take 2, (map f($1), (b[0..2]), True); }
auto sub f160() { auto b = au(); return take 2, (map f($1), b[0..3][0..2], True); }
auto sub f161() { auto b = au(); return take 2, (map f($1), b[1..], True); }
auto sub f162() { Holder o(); return take 2, (map f($1), o.b[0..2], True); }
auto sub f163() { hash<auto> h = {"b": au()}; return take 2, (map f($1), h.b[0..2], True); }
auto sub f164() { return take 2, (map f($1), gb[0..2], True); }
auto sub f165() { auto x = au(); reference<auto> b = \x; return take 2, (map f($1), b[0..2], True); }
auto sub f166() { list<int> b = (5, 6, 7, 8); return take 2, (map f($1), b[0..2], True); }
auto sub f167() { auto b = (5, 6, 7, 8); return take 2, (map f($1), b[0..2], True); }
auto sub f168() { string b = "5678"; return take 2, (map f($1), b[0..2], True); }
auto sub f169() { auto x = au(); auto b = x[0..2]; return take 2, (map f($1), b, True); }
auto sub f170() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return take 2, (map f($1), b, True); }
auto sub f171() { buffer<int64> b = ti(); return drop 1, (select b[0..2], yes($1)); }
auto sub f172() { *buffer<int64> b = oi(); return drop 1, (select b[0..2], yes($1)); }
auto sub f173() { auto b = au(); return drop 1, (select b[0..2], yes($1)); }
auto sub f174() { return drop 1, (select ti()[0..2], yes($1)); }
auto sub f175() { return drop 1, (select au()[0..2], yes($1)); }
auto sub f176() { auto b = au(); return drop 1, (select (b[0..2]), yes($1)); }
auto sub f177() { auto b = au(); return drop 1, (select b[0..3][0..2], yes($1)); }
auto sub f178() { auto b = au(); return drop 1, (select b[1..], yes($1)); }
auto sub f179() { Holder o(); return drop 1, (select o.b[0..2], yes($1)); }
auto sub f180() { hash<auto> h = {"b": au()}; return drop 1, (select h.b[0..2], yes($1)); }
auto sub f181() { return drop 1, (select gb[0..2], yes($1)); }
auto sub f182() { auto x = au(); reference<auto> b = \x; return drop 1, (select b[0..2], yes($1)); }
auto sub f183() { list<int> b = (5, 6, 7, 8); return drop 1, (select b[0..2], yes($1)); }
auto sub f184() { auto b = (5, 6, 7, 8); return drop 1, (select b[0..2], yes($1)); }
auto sub f185() { string b = "5678"; return drop 1, (select b[0..2], yes($1)); }
auto sub f186() { auto x = au(); auto b = x[0..2]; return drop 1, (select b, yes($1)); }
auto sub f187() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return drop 1, (select b, yes($1)); }
auto sub f188() { buffer<int64> b = ti(); return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f189() { *buffer<int64> b = oi(); return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f190() { auto b = au(); return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f191() { return any $1 == 6, (map f($1), ti()[0..2], True); }
auto sub f192() { return any $1 == 6, (map f($1), au()[0..2], True); }
auto sub f193() { auto b = au(); return any $1 == 6, (map f($1), (b[0..2]), True); }
auto sub f194() { auto b = au(); return any $1 == 6, (map f($1), b[0..3][0..2], True); }
auto sub f195() { auto b = au(); return any $1 == 6, (map f($1), b[1..], True); }
auto sub f196() { Holder o(); return any $1 == 6, (map f($1), o.b[0..2], True); }
auto sub f197() { hash<auto> h = {"b": au()}; return any $1 == 6, (map f($1), h.b[0..2], True); }
auto sub f198() { return any $1 == 6, (map f($1), gb[0..2], True); }
auto sub f199() { auto x = au(); reference<auto> b = \x; return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f200() { list<int> b = (5, 6, 7, 8); return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f201() { auto b = (5, 6, 7, 8); return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f202() { string b = "5678"; return any $1 == 6, (map f($1), b[0..2], True); }
auto sub f203() { auto x = au(); auto b = x[0..2]; return any $1 == 6, (map f($1), b, True); }
auto sub f204() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return any $1 == 6, (map f($1), b, True); }
auto sub f205() {
    buffer<int64> b = ti();
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f206() {
    *buffer<int64> b = oi();
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f207() {
    auto b = au();
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f208() { string r = ""; foreach auto x in (select ti()[0..2], yes($1)) { r += text(x) + ";"; } return r; }
auto sub f209() { string r = ""; foreach auto x in (select au()[0..2], yes($1)) { r += text(x) + ";"; } return r; }
auto sub f210() {
    auto b = au();
    string r = "";
    foreach auto x in (select (b[0..2]), yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f211() {
    auto b = au();
    string r = "";
    foreach auto x in (select b[0..3][0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f212() {
    auto b = au();
    string r = "";
    foreach auto x in (select b[1..], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f213() {
    Holder o();
    string r = "";
    foreach auto x in (select o.b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f214() {
    hash<auto> h = {"b": au()};
    string r = "";
    foreach auto x in (select h.b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f215() { string r = ""; foreach auto x in (select gb[0..2], yes($1)) { r += text(x) + ";"; } return r; }
auto sub f216() {
    list<int> b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f217() {
    auto b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f218() {
    string b = "5678";
    string r = "";
    foreach auto x in (select b[0..2], yes($1)) { r += text(x) + ";"; }
    return r;
}
auto sub f219() {
    buffer<int64> b = ti();
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f220() {
    *buffer<int64> b = oi();
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f221() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f222() { string r = ""; foreach auto x in (map f($1), ti()[0..2]) { r += text(x) + ";"; } return r; }
auto sub f223() { string r = ""; foreach auto x in (map f($1), au()[0..2]) { r += text(x) + ";"; } return r; }
auto sub f224() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), (b[0..2])) { r += text(x) + ";"; }
    return r;
}
auto sub f225() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[0..3][0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f226() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[1..]) { r += text(x) + ";"; }
    return r;
}
auto sub f227() {
    Holder o();
    string r = "";
    foreach auto x in (map f($1), o.b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f228() {
    hash<auto> h = {"b": au()};
    string r = "";
    foreach auto x in (map f($1), h.b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f229() { string r = ""; foreach auto x in (map f($1), gb[0..2]) { r += text(x) + ";"; } return r; }
auto sub f230() {
    list<int> b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f231() {
    auto b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f232() {
    string b = "5678";
    string r = "";
    foreach auto x in (map f($1), b[0..2]) { r += text(x) + ";"; }
    return r;
}
auto sub f233() {
    buffer<int64> b = ti();
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f234() {
    *buffer<int64> b = oi();
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f235() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f236() { string r = ""; foreach auto x in (map f($1), ti()[0..2], True) { r += text(x) + ";"; } return r; }
auto sub f237() { string r = ""; foreach auto x in (map f($1), au()[0..2], True) { r += text(x) + ";"; } return r; }
auto sub f238() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), (b[0..2]), True) { r += text(x) + ";"; }
    return r;
}
auto sub f239() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[0..3][0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f240() {
    auto b = au();
    string r = "";
    foreach auto x in (map f($1), b[1..], True) { r += text(x) + ";"; }
    return r;
}
auto sub f241() {
    Holder o();
    string r = "";
    foreach auto x in (map f($1), o.b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f242() {
    hash<auto> h = {"b": au()};
    string r = "";
    foreach auto x in (map f($1), h.b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f243() { string r = ""; foreach auto x in (map f($1), gb[0..2], True) { r += text(x) + ";"; } return r; }
auto sub f244() {
    list<int> b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f245() {
    auto b = (5, 6, 7, 8);
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f246() {
    string b = "5678";
    string r = "";
    foreach auto x in (map f($1), b[0..2], True) { r += text(x) + ";"; }
    return r;
}
auto sub f247() { auto b = au(); map ($1 == 6 ? fail() : f($1)), b[0..2]; return calls; }
auto sub f248() { map ($1 == 6 ? fail() : f($1)), au()[0..2]; return calls; }
auto sub f249() { auto b = au(); map ($1 == 6 ? fail() : f($1)), (b[0..2]); return calls; }
auto sub f250() { auto b = au(); map ($1 == 6 ? fail() : f($1)), b[0..3][0..2]; return calls; }
auto sub f251() { auto b = au(); map ($1 == 6 ? fail() : f($1)), b[1..]; return calls; }
auto sub f252() { hash<auto> h = {"b": au()}; map ($1 == 6 ? fail() : f($1)), h.b[0..2]; return calls; }
auto sub f253() { map ($1 == 6 ? fail() : f($1)), gb[0..2]; return calls; }
auto sub f254() { auto x = au(); reference<auto> b = \x; map ($1 == 6 ? fail() : f($1)), b[0..2]; return calls; }
auto sub f255() { list<int> b = (5, 6, 7, 8); map ($1 == 6 ? fail() : f($1)), b[0..2]; return calls; }
auto sub f256() { auto b = (5, 6, 7, 8); map ($1 == 6 ? fail() : f($1)), b[0..2]; return calls; }
auto sub f257() { string b = "5678"; map ($1 == 6 ? fail() : f($1)), b[0..2]; return calls; }
auto sub f258() { auto x = au(); auto b = x[0..2]; map ($1 == 6 ? fail() : f($1)), b; return calls; }
auto sub f259() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; map ($1 == 6 ? fail() : f($1)), b; return calls; }
auto sub f260() { buffer<int64> b = ti(); return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f261() { *buffer<int64> b = oi(); return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f262() { auto b = au(); return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f263() { return map {"k" + $#: f($1)}, ti()[0..2]; }
auto sub f264() { return map {"k" + $#: f($1)}, au()[0..2]; }
auto sub f265() { auto b = au(); return map {"k" + $#: f($1)}, (b[0..2]); }
auto sub f266() { auto b = au(); return map {"k" + $#: f($1)}, b[0..3][0..2]; }
auto sub f267() { auto b = au(); return map {"k" + $#: f($1)}, b[1..]; }
auto sub f268() { Holder o(); return map {"k" + $#: f($1)}, o.b[0..2]; }
auto sub f269() { hash<auto> h = {"b": au()}; return map {"k" + $#: f($1)}, h.b[0..2]; }
auto sub f270() { return map {"k" + $#: f($1)}, gb[0..2]; }
auto sub f271() { auto x = au(); reference<auto> b = \x; return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f272() { list<int> b = (5, 6, 7, 8); return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f273() { auto b = (5, 6, 7, 8); return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f274() { string b = "5678"; return map {"k" + $#: f($1)}, b[0..2]; }
auto sub f275() { auto x = au(); auto b = x[0..2]; return map {"k" + $#: f($1)}, b; }
auto sub f276() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return map {"k" + $#: f($1)}, b; }
auto sub f277() { buffer<int64> b = ti(); return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f278() { *buffer<int64> b = oi(); return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f279() { auto b = au(); return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f280() { return map {"k" + $#: f($1)}, ti()[0..2], True; }
auto sub f281() { return map {"k" + $#: f($1)}, au()[0..2], True; }
auto sub f282() { auto b = au(); return map {"k" + $#: f($1)}, (b[0..2]), True; }
auto sub f283() { auto b = au(); return map {"k" + $#: f($1)}, b[0..3][0..2], True; }
auto sub f284() { auto b = au(); return map {"k" + $#: f($1)}, b[1..], True; }
auto sub f285() { Holder o(); return map {"k" + $#: f($1)}, o.b[0..2], True; }
auto sub f286() { hash<auto> h = {"b": au()}; return map {"k" + $#: f($1)}, h.b[0..2], True; }
auto sub f287() { return map {"k" + $#: f($1)}, gb[0..2], True; }
auto sub f288() { auto x = au(); reference<auto> b = \x; return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f289() { list<int> b = (5, 6, 7, 8); return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f290() { auto b = (5, 6, 7, 8); return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f291() { string b = "5678"; return map {"k" + $#: f($1)}, b[0..2], True; }
auto sub f292() { auto x = au(); auto b = x[0..2]; return map {"k" + $#: f($1)}, b, True; }
auto sub f293() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return map {"k" + $#: f($1)}, b, True; }
auto sub f294() { buffer<int64> b = ti(); return p_buffer((select b[0..2], True)); }
auto sub f295() { *buffer<int64> b = oi(); return p_buffer((select b[0..2], True)); }
auto sub f296() { auto b = au(); return p_buffer((select b[0..2], True)); }
auto sub f297() { return p_buffer((select ti()[0..2], True)); }
auto sub f298() { return p_buffer((select au()[0..2], True)); }
auto sub f299() { auto b = au(); return p_buffer((select (b[0..2]), True)); }
auto sub f300() { auto b = au(); return p_buffer((select b[0..3][0..2], True)); }
auto sub f301() { auto b = au(); return p_buffer((select b[1..], True)); }
auto sub f302() { Holder o(); return p_buffer((select o.b[0..2], True)); }
auto sub f303() { hash<auto> h = {"b": au()}; return p_buffer((select h.b[0..2], True)); }
auto sub f304() { return p_buffer((select gb[0..2], True)); }
auto sub f305() { auto x = au(); reference<auto> b = \x; return p_buffer((select b[0..2], True)); }
auto sub f306() { auto b = (5, 6, 7, 8); return p_buffer((select b[0..2], True)); }
auto sub f307() { auto x = au(); auto b = x[0..2]; return p_buffer((select b, True)); }
auto sub f308() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return p_buffer((select b, True)); }
auto sub f309() { buffer<int64> b = ti(); return p_buffer((map $1, b[0..2], True)); }
auto sub f310() { *buffer<int64> b = oi(); return p_buffer((map $1, b[0..2], True)); }
auto sub f311() { auto b = au(); return p_buffer((map $1, b[0..2], True)); }
auto sub f312() { return p_buffer((map $1, ti()[0..2], True)); }
auto sub f313() { return p_buffer((map $1, au()[0..2], True)); }
auto sub f314() { auto b = au(); return p_buffer((map $1, (b[0..2]), True)); }
auto sub f315() { auto b = au(); return p_buffer((map $1, b[0..3][0..2], True)); }
auto sub f316() { auto b = au(); return p_buffer((map $1, b[1..], True)); }
auto sub f317() { Holder o(); return p_buffer((map $1, o.b[0..2], True)); }
auto sub f318() { hash<auto> h = {"b": au()}; return p_buffer((map $1, h.b[0..2], True)); }
auto sub f319() { return p_buffer((map $1, gb[0..2], True)); }
auto sub f320() { auto x = au(); reference<auto> b = \x; return p_buffer((map $1, b[0..2], True)); }
auto sub f321() { auto b = (5, 6, 7, 8); return p_buffer((map $1, b[0..2], True)); }
auto sub f322() { string b = "5678"; return p_buffer((map $1, b[0..2], True)); }
auto sub f323() { auto x = au(); auto b = x[0..2]; return p_buffer((map $1, b, True)); }
auto sub f324() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return p_buffer((map $1, b, True)); }
auto sub f325() { buffer<int64> b = ti(); return p_optional((select b[0..2], True)); }
auto sub f326() { *buffer<int64> b = oi(); return p_optional((select b[0..2], True)); }
auto sub f327() { auto b = au(); return p_optional((select b[0..2], True)); }
auto sub f328() { return p_optional((select ti()[0..2], True)); }
auto sub f329() { return p_optional((select au()[0..2], True)); }
auto sub f330() { auto b = au(); return p_optional((select (b[0..2]), True)); }
auto sub f331() { auto b = au(); return p_optional((select b[0..3][0..2], True)); }
auto sub f332() { auto b = au(); return p_optional((select b[1..], True)); }
auto sub f333() { Holder o(); return p_optional((select o.b[0..2], True)); }
auto sub f334() { hash<auto> h = {"b": au()}; return p_optional((select h.b[0..2], True)); }
auto sub f335() { return p_optional((select gb[0..2], True)); }
auto sub f336() { auto x = au(); reference<auto> b = \x; return p_optional((select b[0..2], True)); }
auto sub f337() { auto b = (5, 6, 7, 8); return p_optional((select b[0..2], True)); }
auto sub f338() { auto x = au(); auto b = x[0..2]; return p_optional((select b, True)); }
auto sub f339() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return p_optional((select b, True)); }
auto sub f340() { buffer<int64> b = ti(); buffer<int64> z = select b[0..2], True; return z; }
auto sub f341() { *buffer<int64> b = oi(); buffer<int64> z = select b[0..2], True; return z; }
auto sub f342() { auto b = au(); buffer<int64> z = select b[0..2], True; return z; }
auto sub f343() { buffer<int64> z = select ti()[0..2], True; return z; }
auto sub f344() { buffer<int64> z = select au()[0..2], True; return z; }
auto sub f345() { auto b = au(); buffer<int64> z = select (b[0..2]), True; return z; }
auto sub f346() { auto b = au(); buffer<int64> z = select b[0..3][0..2], True; return z; }
auto sub f347() { auto b = au(); buffer<int64> z = select b[1..], True; return z; }
auto sub f348() { Holder o(); buffer<int64> z = select o.b[0..2], True; return z; }
auto sub f349() { hash<auto> h = {"b": au()}; buffer<int64> z = select h.b[0..2], True; return z; }
auto sub f350() { buffer<int64> z = select gb[0..2], True; return z; }
auto sub f351() { auto x = au(); reference<auto> b = \x; buffer<int64> z = select b[0..2], True; return z; }
auto sub f352() { auto b = (5, 6, 7, 8); buffer<int64> z = select b[0..2], True; return z; }
auto sub f353() { auto x = au(); auto b = x[0..2]; buffer<int64> z = select b, True; return z; }
auto sub f354() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; buffer<int64> z = select b, True; return z; }
auto sub f355() { buffer<int64> b = ti(); code c = buffer<int64> sub () { return select b[0..2], True; }; return c(); }
auto sub f356() { *buffer<int64> b = oi(); code c = buffer<int64> sub () { return select b[0..2], True; }; return c(); }
auto sub f357() { auto b = au(); code c = buffer<int64> sub () { return select b[0..2], True; }; return c(); }
auto sub f358() { code c = buffer<int64> sub () { return select ti()[0..2], True; }; return c(); }
auto sub f359() { code c = buffer<int64> sub () { return select au()[0..2], True; }; return c(); }
auto sub f360() { auto b = au(); code c = buffer<int64> sub () { return select (b[0..2]), True; }; return c(); }
auto sub f361() { auto b = au(); code c = buffer<int64> sub () { return select b[0..3][0..2], True; }; return c(); }
auto sub f362() { auto b = au(); code c = buffer<int64> sub () { return select b[1..], True; }; return c(); }
auto sub f363() { Holder o(); code c = buffer<int64> sub () { return select o.b[0..2], True; }; return c(); }
auto sub f364() {
    hash<auto> h = {"b": au()};
    code c = buffer<int64> sub () { return select h.b[0..2], True; };
    return c();
}
auto sub f365() { code c = buffer<int64> sub () { return select gb[0..2], True; }; return c(); }
auto sub f366() {
    auto x = au();
    reference<auto> b = \x;
    code c = buffer<int64> sub () { return select b[0..2], True; };
    return c();
}
auto sub f367() { auto b = (5, 6, 7, 8); code c = buffer<int64> sub () { return select b[0..2], True; }; return c(); }
auto sub f368() {
    auto x = au();
    auto b = x[0..2];
    code c = buffer<int64> sub () { return select b, True; };
    return c();
}
auto sub f369() {
    buffer<int64> x = ti();
    buffer<int64> b = x[0..2];
    code c = buffer<int64> sub () { return select b, True; };
    return c();
}
auto sub f370() { buffer<int64> b = ti(); hash<string, buffer<int64>> z; z.a = select b[0..2], True; return z.a; }
auto sub f371() { *buffer<int64> b = oi(); hash<string, buffer<int64>> z; z.a = select b[0..2], True; return z.a; }
auto sub f372() { auto b = au(); hash<string, buffer<int64>> z; z.a = select b[0..2], True; return z.a; }
auto sub f373() { hash<string, buffer<int64>> z; z.a = select ti()[0..2], True; return z.a; }
auto sub f374() { hash<string, buffer<int64>> z; z.a = select au()[0..2], True; return z.a; }
auto sub f375() { auto b = au(); hash<string, buffer<int64>> z; z.a = select (b[0..2]), True; return z.a; }
auto sub f376() { auto b = au(); hash<string, buffer<int64>> z; z.a = select b[0..3][0..2], True; return z.a; }
auto sub f377() { auto b = au(); hash<string, buffer<int64>> z; z.a = select b[1..], True; return z.a; }
auto sub f378() { Holder o(); hash<string, buffer<int64>> z; z.a = select o.b[0..2], True; return z.a; }
auto sub f379() { hash<auto> h = {"b": au()}; hash<string, buffer<int64>> z; z.a = select h.b[0..2], True; return z.a; }
auto sub f380() { hash<string, buffer<int64>> z; z.a = select gb[0..2], True; return z.a; }
auto sub f381() {
    auto x = au();
    reference<auto> b = \x;
    hash<string, buffer<int64>> z;
    z.a = select b[0..2], True;
    return z.a;
}
auto sub f382() { auto b = (5, 6, 7, 8); hash<string, buffer<int64>> z; z.a = select b[0..2], True; return z.a; }
auto sub f383() { auto x = au(); auto b = x[0..2]; hash<string, buffer<int64>> z; z.a = select b, True; return z.a; }
auto sub f384() {
    buffer<int64> x = ti();
    buffer<int64> b = x[0..2];
    hash<string, buffer<int64>> z;
    z.a = select b, True;
    return z.a;
}
auto sub f385() { auto b = au(); return p_string((select b[0..2], True)); }
auto sub f386() { return p_string((select au()[0..2], True)); }
auto sub f387() { auto b = au(); return p_string((select (b[0..2]), True)); }
auto sub f388() { auto b = au(); return p_string((select b[0..3][0..2], True)); }
auto sub f389() { auto b = au(); return p_string((select b[1..], True)); }
auto sub f390() { hash<auto> h = {"b": au()}; return p_string((select h.b[0..2], True)); }
auto sub f391() { return p_string((select gb[0..2], True)); }
auto sub f392() { auto x = au(); reference<auto> b = \x; return p_string((select b[0..2], True)); }
auto sub f393() { auto b = (5, 6, 7, 8); return p_string((select b[0..2], True)); }
auto sub f394() { string b = "5678"; return p_string((select b[0..2], True)); }
auto sub f395() { auto x = au(); auto b = x[0..2]; return p_string((select b, True)); }
auto sub f396() { buffer<int64> b = ti(); return p_string((map $1, b[0..2])); }
auto sub f397() { *buffer<int64> b = oi(); return p_string((map $1, b[0..2])); }
auto sub f398() { auto b = au(); return p_string((map $1, b[0..2])); }
auto sub f399() { return p_string((map $1, ti()[0..2])); }
auto sub f400() { return p_string((map $1, au()[0..2])); }
auto sub f401() { auto b = au(); return p_string((map $1, (b[0..2]))); }
auto sub f402() { auto b = au(); return p_string((map $1, b[0..3][0..2])); }
auto sub f403() { auto b = au(); return p_string((map $1, b[1..])); }
auto sub f404() { Holder o(); return p_string((map $1, o.b[0..2])); }
auto sub f405() { hash<auto> h = {"b": au()}; return p_string((map $1, h.b[0..2])); }
auto sub f406() { return p_string((map $1, gb[0..2])); }
auto sub f407() { auto x = au(); reference<auto> b = \x; return p_string((map $1, b[0..2])); }
auto sub f408() { auto b = (5, 6, 7, 8); return p_string((map $1, b[0..2])); }
auto sub f409() { string b = "5678"; return p_string((map $1, b[0..2])); }
auto sub f410() { auto x = au(); auto b = x[0..2]; return p_string((map $1, b)); }
auto sub f411() { buffer<int64> x = ti(); buffer<int64> b = x[0..2]; return p_string((map $1, b)); }

list<string> names = (
    "map statement: untyped",
    "map statement: untyped call",
    "map statement: parentheses",
    "map statement: slice of a slice",
    "map statement: open end",
    "map statement: element",
    "map statement: global",
    "map statement: reference",
    "map statement: list",
    "map statement: untyped list",
    "map statement: string",
    "map statement: variable",
    "map statement: typed variable",
    "map condition statement: slice",
    "map condition statement: optional",
    "map condition statement: untyped",
    "map condition statement: call",
    "map condition statement: untyped call",
    "map condition statement: parentheses",
    "map condition statement: slice of a slice",
    "map condition statement: open end",
    "map condition statement: member",
    "map condition statement: element",
    "map condition statement: global",
    "map condition statement: reference",
    "map condition statement: list",
    "map condition statement: untyped list",
    "map condition statement: string",
    "map condition statement: variable",
    "map condition statement: typed variable",
    "select calls: slice",
    "select calls: optional",
    "select calls: untyped",
    "select calls: call",
    "select calls: untyped call",
    "select calls: parentheses",
    "select calls: slice of a slice",
    "select calls: open end",
    "select calls: member",
    "select calls: element",
    "select calls: global",
    "select calls: reference",
    "select calls: list",
    "select calls: untyped list",
    "select calls: string",
    "select calls: variable",
    "select calls: typed variable",
    "foldl select: slice",
    "foldl select: optional",
    "foldl select: untyped",
    "foldl select: call",
    "foldl select: untyped call",
    "foldl select: parentheses",
    "foldl select: slice of a slice",
    "foldl select: open end",
    "foldl select: member",
    "foldl select: element",
    "foldl select: global",
    "foldl select: reference",
    "foldl select: list",
    "foldl select: untyped list",
    "foldl select: string",
    "foldl select: variable",
    "foldl select: typed variable",
    "foldl map: slice",
    "foldl map: optional",
    "foldl map: untyped",
    "foldl map: call",
    "foldl map: untyped call",
    "foldl map: parentheses",
    "foldl map: slice of a slice",
    "foldl map: open end",
    "foldl map: member",
    "foldl map: element",
    "foldl map: global",
    "foldl map: reference",
    "foldl map: list",
    "foldl map: untyped list",
    "foldl map: string",
    "foldl map: variable",
    "foldl map: typed variable",
    "foldl map condition: slice",
    "foldl map condition: optional",
    "foldl map condition: untyped",
    "foldl map condition: call",
    "foldl map condition: untyped call",
    "foldl map condition: parentheses",
    "foldl map condition: slice of a slice",
    "foldl map condition: open end",
    "foldl map condition: member",
    "foldl map condition: element",
    "foldl map condition: global",
    "foldl map condition: reference",
    "foldl map condition: list",
    "foldl map condition: untyped list",
    "foldl map condition: string",
    "foldl map condition: variable",
    "foldl map condition: typed variable",
    "foldr select: list",
    "foldr select: untyped list",
    "foldr select: string",
    "foldr select: variable",
    "foldr select: typed variable",
    "first select: slice",
    "first select: optional",
    "first select: untyped",
    "first select: call",
    "first select: untyped call",
    "first select: parentheses",
    "first select: slice of a slice",
    "first select: open end",
    "first select: member",
    "first select: element",
    "first select: global",
    "first select: reference",
    "first select: list",
    "first select: untyped list",
    "first select: string",
    "first select: variable",
    "first select: typed variable",
    "first map: slice",
    "first map: optional",
    "first map: untyped",
    "first map: call",
    "first map: untyped call",
    "first map: parentheses",
    "first map: slice of a slice",
    "first map: open end",
    "first map: member",
    "first map: element",
    "first map: global",
    "first map: reference",
    "first map: list",
    "first map: untyped list",
    "first map: string",
    "first map: variable",
    "first map: typed variable",
    "first map condition: slice",
    "first map condition: optional",
    "first map condition: untyped",
    "first map condition: call",
    "first map condition: untyped call",
    "first map condition: parentheses",
    "first map condition: slice of a slice",
    "first map condition: open end",
    "first map condition: member",
    "first map condition: element",
    "first map condition: global",
    "first map condition: reference",
    "first map condition: list",
    "first map condition: untyped list",
    "first map condition: string",
    "first map condition: variable",
    "first map condition: typed variable",
    "take map condition: slice",
    "take map condition: optional",
    "take map condition: untyped",
    "take map condition: call",
    "take map condition: untyped call",
    "take map condition: parentheses",
    "take map condition: slice of a slice",
    "take map condition: open end",
    "take map condition: member",
    "take map condition: element",
    "take map condition: global",
    "take map condition: reference",
    "take map condition: list",
    "take map condition: untyped list",
    "take map condition: string",
    "take map condition: variable",
    "take map condition: typed variable",
    "drop select: slice",
    "drop select: optional",
    "drop select: untyped",
    "drop select: call",
    "drop select: untyped call",
    "drop select: parentheses",
    "drop select: slice of a slice",
    "drop select: open end",
    "drop select: member",
    "drop select: element",
    "drop select: global",
    "drop select: reference",
    "drop select: list",
    "drop select: untyped list",
    "drop select: string",
    "drop select: variable",
    "drop select: typed variable",
    "any map condition: slice",
    "any map condition: optional",
    "any map condition: untyped",
    "any map condition: call",
    "any map condition: untyped call",
    "any map condition: parentheses",
    "any map condition: slice of a slice",
    "any map condition: open end",
    "any map condition: member",
    "any map condition: element",
    "any map condition: global",
    "any map condition: reference",
    "any map condition: list",
    "any map condition: untyped list",
    "any map condition: string",
    "any map condition: variable",
    "any map condition: typed variable",
    "foreach select: slice",
    "foreach select: optional",
    "foreach select: untyped",
    "foreach select: call",
    "foreach select: untyped call",
    "foreach select: parentheses",
    "foreach select: slice of a slice",
    "foreach select: open end",
    "foreach select: member",
    "foreach select: element",
    "foreach select: global",
    "foreach select: list",
    "foreach select: untyped list",
    "foreach select: string",
    "foreach map: slice",
    "foreach map: optional",
    "foreach map: untyped",
    "foreach map: call",
    "foreach map: untyped call",
    "foreach map: parentheses",
    "foreach map: slice of a slice",
    "foreach map: open end",
    "foreach map: member",
    "foreach map: element",
    "foreach map: global",
    "foreach map: list",
    "foreach map: untyped list",
    "foreach map: string",
    "foreach map condition: slice",
    "foreach map condition: optional",
    "foreach map condition: untyped",
    "foreach map condition: call",
    "foreach map condition: untyped call",
    "foreach map condition: parentheses",
    "foreach map condition: slice of a slice",
    "foreach map condition: open end",
    "foreach map condition: member",
    "foreach map condition: element",
    "foreach map condition: global",
    "foreach map condition: list",
    "foreach map condition: untyped list",
    "foreach map condition: string",
    "exception: untyped",
    "exception: untyped call",
    "exception: parentheses",
    "exception: slice of a slice",
    "exception: open end",
    "exception: element",
    "exception: global",
    "exception: reference",
    "exception: list",
    "exception: untyped list",
    "exception: string",
    "exception: variable",
    "exception: typed variable",
    "hash map: slice",
    "hash map: optional",
    "hash map: untyped",
    "hash map: call",
    "hash map: untyped call",
    "hash map: parentheses",
    "hash map: slice of a slice",
    "hash map: open end",
    "hash map: member",
    "hash map: element",
    "hash map: global",
    "hash map: reference",
    "hash map: list",
    "hash map: untyped list",
    "hash map: string",
    "hash map: variable",
    "hash map: typed variable",
    "hash map condition: slice",
    "hash map condition: optional",
    "hash map condition: untyped",
    "hash map condition: call",
    "hash map condition: untyped call",
    "hash map condition: parentheses",
    "hash map condition: slice of a slice",
    "hash map condition: open end",
    "hash map condition: member",
    "hash map condition: element",
    "hash map condition: global",
    "hash map condition: reference",
    "hash map condition: list",
    "hash map condition: untyped list",
    "hash map condition: string",
    "hash map condition: variable",
    "hash map condition: typed variable",
    "select, buffer argument: slice",
    "select, buffer argument: optional",
    "select, buffer argument: untyped",
    "select, buffer argument: call",
    "select, buffer argument: untyped call",
    "select, buffer argument: parentheses",
    "select, buffer argument: slice of a slice",
    "select, buffer argument: open end",
    "select, buffer argument: member",
    "select, buffer argument: element",
    "select, buffer argument: global",
    "select, buffer argument: reference",
    "select, buffer argument: untyped list",
    "select, buffer argument: variable",
    "select, buffer argument: typed variable",
    "map condition, buffer argument: slice",
    "map condition, buffer argument: optional",
    "map condition, buffer argument: untyped",
    "map condition, buffer argument: call",
    "map condition, buffer argument: untyped call",
    "map condition, buffer argument: parentheses",
    "map condition, buffer argument: slice of a slice",
    "map condition, buffer argument: open end",
    "map condition, buffer argument: member",
    "map condition, buffer argument: element",
    "map condition, buffer argument: global",
    "map condition, buffer argument: reference",
    "map condition, buffer argument: untyped list",
    "map condition, buffer argument: string",
    "map condition, buffer argument: variable",
    "map condition, buffer argument: typed variable",
    "select, optional argument: slice",
    "select, optional argument: optional",
    "select, optional argument: untyped",
    "select, optional argument: call",
    "select, optional argument: untyped call",
    "select, optional argument: parentheses",
    "select, optional argument: slice of a slice",
    "select, optional argument: open end",
    "select, optional argument: member",
    "select, optional argument: element",
    "select, optional argument: global",
    "select, optional argument: reference",
    "select, optional argument: untyped list",
    "select, optional argument: variable",
    "select, optional argument: typed variable",
    "select, buffer variable: slice",
    "select, buffer variable: optional",
    "select, buffer variable: untyped",
    "select, buffer variable: call",
    "select, buffer variable: untyped call",
    "select, buffer variable: parentheses",
    "select, buffer variable: slice of a slice",
    "select, buffer variable: open end",
    "select, buffer variable: member",
    "select, buffer variable: element",
    "select, buffer variable: global",
    "select, buffer variable: reference",
    "select, buffer variable: untyped list",
    "select, buffer variable: variable",
    "select, buffer variable: typed variable",
    "select, buffer returned: slice",
    "select, buffer returned: optional",
    "select, buffer returned: untyped",
    "select, buffer returned: call",
    "select, buffer returned: untyped call",
    "select, buffer returned: parentheses",
    "select, buffer returned: slice of a slice",
    "select, buffer returned: open end",
    "select, buffer returned: member",
    "select, buffer returned: element",
    "select, buffer returned: global",
    "select, buffer returned: reference",
    "select, buffer returned: untyped list",
    "select, buffer returned: variable",
    "select, buffer returned: typed variable",
    "select, buffer element: slice",
    "select, buffer element: optional",
    "select, buffer element: untyped",
    "select, buffer element: call",
    "select, buffer element: untyped call",
    "select, buffer element: parentheses",
    "select, buffer element: slice of a slice",
    "select, buffer element: open end",
    "select, buffer element: member",
    "select, buffer element: element",
    "select, buffer element: global",
    "select, buffer element: reference",
    "select, buffer element: untyped list",
    "select, buffer element: variable",
    "select, buffer element: typed variable",
    "select, string argument: untyped",
    "select, string argument: untyped call",
    "select, string argument: parentheses",
    "select, string argument: slice of a slice",
    "select, string argument: open end",
    "select, string argument: element",
    "select, string argument: global",
    "select, string argument: reference",
    "select, string argument: untyped list",
    "select, string argument: string",
    "select, string argument: variable",
    "map, string argument: slice",
    "map, string argument: optional",
    "map, string argument: untyped",
    "map, string argument: call",
    "map, string argument: untyped call",
    "map, string argument: parentheses",
    "map, string argument: slice of a slice",
    "map, string argument: open end",
    "map, string argument: member",
    "map, string argument: element",
    "map, string argument: global",
    "map, string argument: reference",
    "map, string argument: untyped list",
    "map, string argument: string",
    "map, string argument: variable",
    "map, string argument: typed variable",
);

for (int r = 0; r < (ARGV[0] ?? "1").toInt(); ++r) {
    for (int i = 0; i < names.size(); ++i) {
        calls = 0;
        string v;
        try {
            v = text(call_function("f" + i));
        } catch (hash<ExceptionInfo> ex) {
            v = ex.err;
        }
        printf("%s: %s, calls %d\n", names[i], v, calls);
    }
}
