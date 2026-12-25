#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# values whose type is not known when the code is lowered, and which are numbers after the optimization: results of
# operators, the value of map over a single value and variables with a constant value, used as elements of literals, as
# arguments and in foreach; literal-number-elements.qtest runs it in every execution mode, where the output must be that
# of the AST interpreter

%modern
%disable-all-warnings

int sub v() { return 9007199254740993; }
float sub nan() { return -@nan@; }
auto sub id(auto v) { return v; }

string sub text(auto v) {
    return exists v ? sprintf("%s %y ", v.type(), v) : "no value ";
}

auto sub f0() {
    int b = v();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f1() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f2() {
    int b = v();
    string r;
    foreach auto v in ((map $1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f3() {
    hash<auto> h = {"a": ((9007199254740993)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f4() {
    int b = v();
    hash<auto> h = {"a": (map -$1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f5() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map -$1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f6() {
    int b = v();
    string r;
    foreach auto v in ((map -$1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f7() {
    hash<auto> h = {"a": (-(9007199254740993)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f8() {
    int b = v();
    hash<auto> h = {"a": (map +$1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f9() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map +$1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f10() {
    int b = v();
    string r;
    foreach auto v in ((map +$1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f11() {
    hash<auto> h = {"a": (+(9007199254740993)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f12() {
    int b = v();
    hash<auto> h = {"a": (map -(-$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f13() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map -(-$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f14() {
    int b = v();
    string r;
    foreach auto v in ((map -(-$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f15() {
    hash<auto> h = {"a": (-(-(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f16() {
    int b = v();
    hash<auto> h = {"a": (map ~$1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f17() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map ~$1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f18() {
    int b = v();
    string r;
    foreach auto v in ((map ~$1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f19() {
    hash<auto> h = {"a": (~(9007199254740993)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f20() {
    int b = v();
    hash<auto> h = {"a": (map !$1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f21() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map !$1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f22() {
    int b = v();
    string r;
    foreach auto v in ((map !$1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f23() {
    hash<auto> h = {"a": (!(9007199254740993)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f24() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 + k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f25() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 + k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f26() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 + k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f27() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) + k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f28() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 - k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f29() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 - k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f30() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 - k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f31() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) - k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f32() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 * k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f33() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 * k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f34() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 * k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f35() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) * k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f36() {
    int b = v();
    hash<auto> h = {"a": (map $1 / 1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f37() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 / 1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f38() {
    int b = v();
    string r;
    foreach auto v in ((map $1 / 1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f39() {
    hash<auto> h = {"a": ((9007199254740993) / 1), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f40() {
    int b = v();
    hash<auto> h = {"a": (map $1 % 9007199254740999, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f41() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 % 9007199254740999, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f42() {
    int b = v();
    string r;
    foreach auto v in ((map $1 % 9007199254740999, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f43() {
    hash<auto> h = {"a": ((9007199254740993) % 9007199254740999), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f44() {
    int b = v();
    hash<auto> h = {"a": (map $1 & 9223372036854775807, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f45() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 & 9223372036854775807, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f46() {
    int b = v();
    string r;
    foreach auto v in ((map $1 & 9223372036854775807, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f47() {
    hash<auto> h = {"a": ((9007199254740993) & 9223372036854775807), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f48() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 | k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f49() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 | k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f50() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 | k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f51() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) | k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f52() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 ^ k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f53() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 ^ k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f54() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 ^ k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f55() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) ^ k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f56() {
    int b = v();
    hash<auto> h = {"a": (map $1 << 1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f57() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 << 1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f58() {
    int b = v();
    string r;
    foreach auto v in ((map $1 << 1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f59() {
    hash<auto> h = {"a": ((9007199254740993) << 1), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f60() {
    int b = v();
    hash<auto> h = {"a": (map $1 >> 1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f61() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 >> 1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f62() {
    int b = v();
    string r;
    foreach auto v in ((map $1 >> 1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f63() {
    hash<auto> h = {"a": ((9007199254740993) >> 1), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f64() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 < k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f65() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 < k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f66() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 < k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f67() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) < k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f68() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map $1 <=> k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f69() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1 <=> k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f70() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map $1 <=> k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f71() {
    int k = 3;
    hash<auto> h = {"a": ((9007199254740993) <=> k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f72() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map -$1 + k, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f73() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map -$1 + k, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f74() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map -$1 + k, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f75() {
    int k = 3;
    hash<auto> h = {"a": (-(9007199254740993) + k), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f76() {
    int b = v();
    auto l = 5;
    hash<auto> h = {"a": (map (l = -$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f77() {
    int b = v();
    auto l = 5;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map (l = -$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f78() {
    int b = v();
    auto l = 5;
    string r;
    foreach auto v in ((map (l = -$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f79() {
    auto l = 5;
    hash<auto> h = {"a": ((l = -(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f80() {
    int b = v();
    auto l = 5;
    hash<auto> h = {"a": (map (l += $1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f81() {
    int b = v();
    auto l = 5;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map (l += $1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f82() {
    int b = v();
    auto l = 5;
    string r;
    foreach auto v in ((map (l += $1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f83() {
    auto l = 5;
    hash<auto> h = {"a": ((l += (9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f84() {
    int b = v();
    hash<auto> h = {"a": (map int(-$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f85() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map int(-$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f86() {
    int b = v();
    string r;
    foreach auto v in ((map int(-$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f87() {
    hash<auto> h = {"a": (int(-(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f88() {
    int b = v();
    hash<auto> h = {"a": (map abs(-$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f89() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map abs(-$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f90() {
    int b = v();
    string r;
    foreach auto v in ((map abs(-$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f91() {
    hash<auto> h = {"a": (abs(-(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f92() {
    int b = v();
    hash<auto> h = {"a": (map cast<int>(-$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f93() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map cast<int>(-$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f94() {
    int b = v();
    string r;
    foreach auto v in ((map cast<int>(-$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f95() {
    hash<auto> h = {"a": (cast<int>(-(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f96() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map (-$1 ?? k), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f97() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map (-$1 ?? k), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f98() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map (-$1 ?? k), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f99() {
    int k = 3;
    hash<auto> h = {"a": ((-(9007199254740993) ?? k)), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f100() {
    int b = v();
    int k = 3;
    hash<auto> h = {"a": (map (k ? -$1 : $1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f101() {
    int b = v();
    int k = 3;
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map (k ? -$1 : $1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f102() {
    int b = v();
    int k = 3;
    string r;
    foreach auto v in ((map (k ? -$1 : $1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f103() {
    int k = 3;
    hash<auto> h = {"a": ((k ? -(9007199254740993) : (9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f104() {
    int b = v();
    hash<auto> h = {"a": (map id(-$1), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f105() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map id(-$1), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f106() {
    int b = v();
    string r;
    foreach auto v in ((map id(-$1), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f107() {
    hash<auto> h = {"a": (id(-(9007199254740993))), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f108() {
    int b = v();
    hash<auto> h = {"a": (map (-$1).toInt(), b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f109() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map (-$1).toInt(), b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f110() {
    int b = v();
    string r;
    foreach auto v in ((map (-$1).toInt(), b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f111() {
    hash<auto> h = {"a": ((-(9007199254740993)).toInt()), "b": 1};
    return text(h.a) + text(h.a) + text(9007199254740993);
}

auto sub f112() {
    int b = v();
    hash<auto> h = {"a": (map $#, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f113() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $#, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f114() {
    int b = v();
    string r;
    foreach auto v in ((map $#, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f115() {
    int b = v();
    float f = nan();
    hash<auto> h = {"a": (map -f, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f116() {
    int b = v();
    float f = nan();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map -f, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f117() {
    int b = v();
    float f = nan();
    string r;
    foreach auto v in ((map -f, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f118() {
    int b = v();
    hash<auto> h = {"a": (b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f119() {
    int b = v();
    list<auto> h = ((map $1, b), 1);
    return text(h[0]) + text(b);
}

auto sub f120() {
    int b = v();
    list<auto> h = ((b), 1);
    return text(h[0]) + text(b);
}

auto sub f121() {
    int b = v();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f122() {
    int b = v();
    hash<auto> h = {"a": (b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f123() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f124() {
    int b = v();
    return text((map $1, b)) + text(b);
}

auto sub f125() {
    int b = v();
    return text((b)) + text(b);
}

auto sub f126() {
    int b = v();
    string r;
    foreach auto v in ((b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f127() {
    int b = v();
    hash<auto> h = {"a": (-b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f128() {
    int b = v();
    list<auto> h = ((map -$1, b), 1);
    return text(h[0]) + text(b);
}

auto sub f129() {
    int b = v();
    list<auto> h = ((-b), 1);
    return text(h[0]) + text(b);
}

auto sub f130() {
    int b = v();
    hash<auto> h = {"a": (map -$1, b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f131() {
    int b = v();
    hash<auto> h = {"a": (-b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f132() {
    int b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (-b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f133() {
    int b = v();
    return text((map -$1, b)) + text(b);
}

auto sub f134() {
    int b = v();
    return text((-b)) + text(b);
}

auto sub f135() {
    int b = v();
    string r;
    foreach auto v in ((-b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f136() {
    timeout b = v();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f137() {
    timeout b = v();
    hash<auto> h = {"a": (b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f138() {
    timeout b = v();
    list<auto> h = ((map $1, b), 1);
    return text(h[0]) + text(b);
}

auto sub f139() {
    timeout b = v();
    list<auto> h = ((b), 1);
    return text(h[0]) + text(b);
}

auto sub f140() {
    timeout b = v();
    hash<auto> h = {"a": (map $1, b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f141() {
    timeout b = v();
    hash<auto> h = {"a": (b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f142() {
    timeout b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map $1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f143() {
    timeout b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f144() {
    timeout b = v();
    return text((map $1, b)) + text(b);
}

auto sub f145() {
    timeout b = v();
    return text((b)) + text(b);
}

auto sub f146() {
    timeout b = v();
    string r;
    foreach auto v in ((map $1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f147() {
    timeout b = v();
    string r;
    foreach auto v in ((b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f148() {
    timeout b = v();
    hash<auto> h = {"a": (map -$1, b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f149() {
    timeout b = v();
    hash<auto> h = {"a": (-b), "b": 1};
    return text(h.a) + text(h.a) + text(b);
}

auto sub f150() {
    timeout b = v();
    list<auto> h = ((map -$1, b), 1);
    return text(h[0]) + text(b);
}

auto sub f151() {
    timeout b = v();
    list<auto> h = ((-b), 1);
    return text(h[0]) + text(b);
}

auto sub f152() {
    timeout b = v();
    hash<auto> h = {"a": (map -$1, b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f153() {
    timeout b = v();
    hash<auto> h = {"a": (-b), "b": 1};
    hash<auto> g = {"c": h.a, "d": h.a};
    return text(g.c) + text(h.a) + text(g.d);
}

auto sub f154() {
    timeout b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (map -$1, b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f155() {
    timeout b = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"a": (-b), "b": i};
        r += text(h.a) + text(h.a);
    }
    return r;
}

auto sub f156() {
    timeout b = v();
    return text((map -$1, b)) + text(b);
}

auto sub f157() {
    timeout b = v();
    return text((-b)) + text(b);
}

auto sub f158() {
    timeout b = v();
    string r;
    foreach auto v in ((map -$1, b)) {
        r += text(v);
    }
    return r + text(b);
}

auto sub f159() {
    timeout b = v();
    string r;
    foreach auto v in ((-b)) {
        r += text(v);
    }
    return r + text(b);
}

list<string> names = (
    "hash, map: value of int",
    "loop, map: value of int",
    "foreach, map: value of int",
    "hash, operator: value of constant",
    "hash, map: minus of int",
    "loop, map: minus of int",
    "foreach, map: minus of int",
    "hash, operator: minus of constant",
    "hash, map: plus of int",
    "loop, map: plus of int",
    "foreach, map: plus of int",
    "hash, operator: plus of constant",
    "hash, map: minus twice of int",
    "loop, map: minus twice of int",
    "foreach, map: minus twice of int",
    "hash, operator: minus twice of constant",
    "hash, map: complement of int",
    "loop, map: complement of int",
    "foreach, map: complement of int",
    "hash, operator: complement of constant",
    "hash, map: not of int",
    "loop, map: not of int",
    "foreach, map: not of int",
    "hash, operator: not of constant",
    "hash, map: sum of int",
    "loop, map: sum of int",
    "foreach, map: sum of int",
    "hash, operator: sum of constant",
    "hash, map: difference of int",
    "loop, map: difference of int",
    "foreach, map: difference of int",
    "hash, operator: difference of constant",
    "hash, map: product of int",
    "loop, map: product of int",
    "foreach, map: product of int",
    "hash, operator: product of constant",
    "hash, map: quotient of int",
    "loop, map: quotient of int",
    "foreach, map: quotient of int",
    "hash, operator: quotient of constant",
    "hash, map: remainder of int",
    "loop, map: remainder of int",
    "foreach, map: remainder of int",
    "hash, operator: remainder of constant",
    "hash, map: and of int",
    "loop, map: and of int",
    "foreach, map: and of int",
    "hash, operator: and of constant",
    "hash, map: or of int",
    "loop, map: or of int",
    "foreach, map: or of int",
    "hash, operator: or of constant",
    "hash, map: exclusive or of int",
    "loop, map: exclusive or of int",
    "foreach, map: exclusive or of int",
    "hash, operator: exclusive or of constant",
    "hash, map: left shift of int",
    "loop, map: left shift of int",
    "foreach, map: left shift of int",
    "hash, operator: left shift of constant",
    "hash, map: right shift of int",
    "loop, map: right shift of int",
    "foreach, map: right shift of int",
    "hash, operator: right shift of constant",
    "hash, map: less of int",
    "loop, map: less of int",
    "foreach, map: less of int",
    "hash, operator: less of constant",
    "hash, map: comparison of int",
    "loop, map: comparison of int",
    "foreach, map: comparison of int",
    "hash, operator: comparison of constant",
    "hash, map: sum of minus of int",
    "loop, map: sum of minus of int",
    "foreach, map: sum of minus of int",
    "hash, operator: sum of minus of constant",
    "hash, map: assignment of int",
    "loop, map: assignment of int",
    "foreach, map: assignment of int",
    "hash, operator: assignment of constant",
    "hash, map: sum assignment of int",
    "loop, map: sum assignment of int",
    "foreach, map: sum assignment of int",
    "hash, operator: sum assignment of constant",
    "hash, map: int() of int",
    "loop, map: int() of int",
    "foreach, map: int() of int",
    "hash, operator: int() of constant",
    "hash, map: abs() of int",
    "loop, map: abs() of int",
    "foreach, map: abs() of int",
    "hash, operator: abs() of constant",
    "hash, map: cast of int",
    "loop, map: cast of int",
    "foreach, map: cast of int",
    "hash, operator: cast of constant",
    "hash, map: coalescing of int",
    "loop, map: coalescing of int",
    "foreach, map: coalescing of int",
    "hash, operator: coalescing of constant",
    "hash, map: conditional of int",
    "loop, map: conditional of int",
    "foreach, map: conditional of int",
    "hash, operator: conditional of constant",
    "hash, map: call of int",
    "loop, map: call of int",
    "foreach, map: call of int",
    "hash, operator: call of constant",
    "hash, map: method of int",
    "loop, map: method of int",
    "foreach, map: method of int",
    "hash, operator: method of constant",
    "hash, map: index of int",
    "loop, map: index of int",
    "foreach, map: index of int",
    "hash, map: float minus of int",
    "loop, map: float minus of int",
    "foreach, map: float minus of int",
    "hash, operator: value of int",
    "list, map: value of int",
    "list, operator: value of int",
    "handed on, map: value of int",
    "handed on, operator: value of int",
    "loop, operator: value of int",
    "argument, map: value of int",
    "argument, operator: value of int",
    "foreach, operator: value of int",
    "hash, operator: minus of int",
    "list, map: minus of int",
    "list, operator: minus of int",
    "handed on, map: minus of int",
    "handed on, operator: minus of int",
    "loop, operator: minus of int",
    "argument, map: minus of int",
    "argument, operator: minus of int",
    "foreach, operator: minus of int",
    "hash, map: value of timeout",
    "hash, operator: value of timeout",
    "list, map: value of timeout",
    "list, operator: value of timeout",
    "handed on, map: value of timeout",
    "handed on, operator: value of timeout",
    "loop, map: value of timeout",
    "loop, operator: value of timeout",
    "argument, map: value of timeout",
    "argument, operator: value of timeout",
    "foreach, map: value of timeout",
    "foreach, operator: value of timeout",
    "hash, map: minus of timeout",
    "hash, operator: minus of timeout",
    "list, map: minus of timeout",
    "list, operator: minus of timeout",
    "handed on, map: minus of timeout",
    "handed on, operator: minus of timeout",
    "loop, map: minus of timeout",
    "loop, operator: minus of timeout",
    "argument, map: minus of timeout",
    "argument, operator: minus of timeout",
    "foreach, map: minus of timeout",
    "foreach, operator: minus of timeout",
);

# rows.q [calls of each function] [a regular expression of the functions]; the results of each function, in their order
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < names.size(); ++i) {
    if (ARGV[1] && !regex(names[i], ARGV[1])) {
        continue;
    }
    string name = "f" + i;
    list<string> results = ();
    for (int r = 0; r < rounds; ++r) {
        string s = call_function(name);
        if (results.last() != s) {
            results += s;
        }
    }
    printf("%s: %s\n", names[i], results.join("; "));
}
