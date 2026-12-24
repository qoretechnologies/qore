#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the value of a variable while and after foreach, map and other operators read it as a single number; the numbers are
# not small, and the optimization knows the value that was assigned; native-number-releases.qtest runs it in every
# execution mode, where the output must be that of the AST interpreter

%modern
%disable-all-warnings

int sub v() { return 9007199254740993; }
float sub nan() { return -@nan@; }
auto sub id(auto v) { return v; }

sub raise(int b) {
    if (b) {
        throw "ERROR ";
    }
}

string sub text(auto v) {
    return exists v ? sprintf("%s %y ", v.type(), v) : "no value ";
}

auto sub f0(int b, float f) {
    int s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f1(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f2(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f3(int b, float f) {
    int s = v();
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f4(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f5(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f6(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f7(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f8(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f9(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f10(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f11(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f12(int b, float f) {
    float s = f;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f13(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f14(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in (s) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f15(int b, float f) {
    int s = b;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f16(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f17(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f18(int b, float f) {
    int s = v();
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f19(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f20(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f21(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f22(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f23(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f24(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f25(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f26(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f27(int b, float f) {
    float s = f;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f28(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f29(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in ((map $1, s)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f30(int b, float f) {
    int s = b;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f31(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f32(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f33(int b, float f) {
    int s = v();
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f34(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f35(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f36(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f37(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f38(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f39(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f40(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f41(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f42(int b, float f) {
    float s = f;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f43(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f44(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in ((map -$1, s)) {
        r += text(-x);
    }
    return r + text(s);
}

auto sub f45(int b, float f) {
    int s = b;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f46(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f47(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f48(int b, float f) {
    int s = v();
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f49(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f50(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f51(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f52(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f53(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f54(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f55(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f56(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f57(int b, float f) {
    float s = f;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f58(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f59(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in ((select s, True)) {
        r += text(x);
    }
    return r + text(s);
}

auto sub f60(int b, float f) {
    int s = b;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f61(int b, float f) {
    int s = b + 1 - 1;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f62(int b, float f) {
    int s = 9007199254740993;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f63(int b, float f) {
    int s = v();
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f64(int b, float f) {
    softint s = b;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f65(int b, float f) {
    softint s = 9007199254740993;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f66(int b, float f) {
    timeout s = b;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f67(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f68(int b, float f) {
    auto s = b;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f69(int b, float f) {
    auto s = 9007199254740993;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f70(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f71(int b, float f) {
    float s = -@nan@;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f72(int b, float f) {
    float s = f;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f73(int b, float f) {
    softfloat s = -@nan@;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f74(int b, float f) {
    float s = f + 1.0;
    string r;
    auto m = map $1, s;
    foreach auto x in (m) {
        r += text(x);
    }
    r += text(m);
    return r + text(s);
}

auto sub f75(int b, float f) {
    int s = b;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f76(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f77(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f78(int b, float f) {
    int s = v();
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f79(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f80(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f81(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f82(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f83(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f84(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f85(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f86(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f87(int b, float f) {
    float s = f;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f88(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f89(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in (s) {
        foreach auto y in (s) {
            r += text(y);
        }
        r += text(x);
    }
    return r + text(s);
}

auto sub f90(int b, float f) {
    int s = b;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f91(int b, float f) {
    int s = b + 1 - 1;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f92(int b, float f) {
    int s = 9007199254740993;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f93(int b, float f) {
    int s = v();
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f94(int b, float f) {
    softint s = b;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f95(int b, float f) {
    softint s = 9007199254740993;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f96(int b, float f) {
    timeout s = b;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f97(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f98(int b, float f) {
    auto s = b;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f99(int b, float f) {
    auto s = 9007199254740993;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f100(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f101(int b, float f) {
    float s = -@nan@;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f102(int b, float f) {
    float s = f;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f103(int b, float f) {
    softfloat s = -@nan@;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f104(int b, float f) {
    float s = f + 1.0;
    string r;
    for (int i = 0; i < 3; ++i) {
        foreach auto x in (s) {
            r += text(x);
        }
    }
    return r + text(s);
}

auto sub f105(int b, float f) {
    int s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f106(int b, float f) {
    int s = b + 1 - 1;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f107(int b, float f) {
    int s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f108(int b, float f) {
    int s = v();
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f109(int b, float f) {
    softint s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f110(int b, float f) {
    softint s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f111(int b, float f) {
    timeout s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f112(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f113(int b, float f) {
    auto s = b;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f114(int b, float f) {
    auto s = 9007199254740993;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f115(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f116(int b, float f) {
    float s = -@nan@;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f117(int b, float f) {
    float s = f;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f118(int b, float f) {
    softfloat s = -@nan@;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f119(int b, float f) {
    float s = f + 1.0;
    string r;
    foreach auto x in (s) {
        r += text(x);
        break;
    }
    return r + text(s);
}

auto sub f120(int b, float f) {
    int s = b;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f121(int b, float f) {
    int s = b + 1 - 1;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f122(int b, float f) {
    int s = 9007199254740993;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f123(int b, float f) {
    int s = v();
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f124(int b, float f) {
    softint s = b;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f125(int b, float f) {
    softint s = 9007199254740993;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f126(int b, float f) {
    timeout s = b;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f127(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f128(int b, float f) {
    auto s = b;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f129(int b, float f) {
    auto s = 9007199254740993;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f130(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f131(int b, float f) {
    float s = -@nan@;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f132(int b, float f) {
    float s = f;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f133(int b, float f) {
    softfloat s = -@nan@;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f134(int b, float f) {
    float s = f + 1.0;
    string r;
    try {
        foreach auto x in (s) {
            r += text(x);
            raise(b);
        }
    } catch (hash<ExceptionInfo> ex) {
        r += ex.err;
    }
    return r + text(s);
}

auto sub f135(int b, float f) {
    int s = b;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f136(int b, float f) {
    int s = b + 1 - 1;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f137(int b, float f) {
    int s = 9007199254740993;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f138(int b, float f) {
    int s = v();
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f139(int b, float f) {
    softint s = b;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f140(int b, float f) {
    softint s = 9007199254740993;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f141(int b, float f) {
    timeout s = b;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f142(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f143(int b, float f) {
    auto s = b;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f144(int b, float f) {
    auto s = 9007199254740993;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f145(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f146(int b, float f) {
    float s = -@nan@;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f147(int b, float f) {
    float s = f;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f148(int b, float f) {
    softfloat s = -@nan@;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f149(int b, float f) {
    float s = f + 1.0;
    string r;
    r = text((map $1, s)) + text(id((map $1, s)));
    return r + text(s);
}

auto sub f150(int b, float f) {
    int s = b;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f151(int b, float f) {
    int s = b + 1 - 1;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f152(int b, float f) {
    int s = 9007199254740993;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f153(int b, float f) {
    int s = v();
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f154(int b, float f) {
    softint s = b;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f155(int b, float f) {
    softint s = 9007199254740993;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f156(int b, float f) {
    timeout s = b;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f157(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f158(int b, float f) {
    auto s = b;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f159(int b, float f) {
    auto s = 9007199254740993;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f160(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f161(int b, float f) {
    float s = -@nan@;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f162(int b, float f) {
    float s = f;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f163(int b, float f) {
    softfloat s = -@nan@;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f164(int b, float f) {
    float s = f + 1.0;
    string r;
    r = text((select s, True)) + text((foldl $1, s));
    return r + text(s);
}

auto sub f165(int b, float f) {
    int s = b;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f166(int b, float f) {
    int s = b + 1 - 1;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f167(int b, float f) {
    int s = 9007199254740993;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f168(int b, float f) {
    int s = v();
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f169(int b, float f) {
    softint s = b;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f170(int b, float f) {
    softint s = 9007199254740993;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f171(int b, float f) {
    timeout s = b;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f172(int b, float f) {
    timeout s = 9007199254740993;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f173(int b, float f) {
    auto s = b;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f174(int b, float f) {
    auto s = 9007199254740993;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f175(int b, float f) {
    int s = b > 5 ? b : 1;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f176(int b, float f) {
    float s = -@nan@;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f177(int b, float f) {
    float s = f;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f178(int b, float f) {
    softfloat s = -@nan@;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

auto sub f179(int b, float f) {
    float s = f + 1.0;
    string r;
    hash<auto> h = {"a": (map $1, s), "b": s};
    r = text(h.a) + text(h.b) + text(h.a);
    return r + text(s);
}

list<string> names = (
    "foreach: int copy",
    "foreach: int sum",
    "foreach: int constant",
    "foreach: int call",
    "foreach: softint copy",
    "foreach: softint constant",
    "foreach: timeout copy",
    "foreach: timeout constant",
    "foreach: auto copy",
    "foreach: auto constant",
    "foreach: int conditional",
    "foreach: float constant",
    "foreach: float copy",
    "foreach: softfloat constant",
    "foreach: float sum",
    "foreach over a map: int copy",
    "foreach over a map: int sum",
    "foreach over a map: int constant",
    "foreach over a map: int call",
    "foreach over a map: softint copy",
    "foreach over a map: softint constant",
    "foreach over a map: timeout copy",
    "foreach over a map: timeout constant",
    "foreach over a map: auto copy",
    "foreach over a map: auto constant",
    "foreach over a map: int conditional",
    "foreach over a map: float constant",
    "foreach over a map: float copy",
    "foreach over a map: softfloat constant",
    "foreach over a map: float sum",
    "foreach over a map of a minus: int copy",
    "foreach over a map of a minus: int sum",
    "foreach over a map of a minus: int constant",
    "foreach over a map of a minus: int call",
    "foreach over a map of a minus: softint copy",
    "foreach over a map of a minus: softint constant",
    "foreach over a map of a minus: timeout copy",
    "foreach over a map of a minus: timeout constant",
    "foreach over a map of a minus: auto copy",
    "foreach over a map of a minus: auto constant",
    "foreach over a map of a minus: int conditional",
    "foreach over a map of a minus: float constant",
    "foreach over a map of a minus: float copy",
    "foreach over a map of a minus: softfloat constant",
    "foreach over a map of a minus: float sum",
    "foreach over a select: int copy",
    "foreach over a select: int sum",
    "foreach over a select: int constant",
    "foreach over a select: int call",
    "foreach over a select: softint copy",
    "foreach over a select: softint constant",
    "foreach over a select: timeout copy",
    "foreach over a select: timeout constant",
    "foreach over a select: auto copy",
    "foreach over a select: auto constant",
    "foreach over a select: int conditional",
    "foreach over a select: float constant",
    "foreach over a select: float copy",
    "foreach over a select: softfloat constant",
    "foreach over a select: float sum",
    "foreach over a map's variable: int copy",
    "foreach over a map's variable: int sum",
    "foreach over a map's variable: int constant",
    "foreach over a map's variable: int call",
    "foreach over a map's variable: softint copy",
    "foreach over a map's variable: softint constant",
    "foreach over a map's variable: timeout copy",
    "foreach over a map's variable: timeout constant",
    "foreach over a map's variable: auto copy",
    "foreach over a map's variable: auto constant",
    "foreach over a map's variable: int conditional",
    "foreach over a map's variable: float constant",
    "foreach over a map's variable: float copy",
    "foreach over a map's variable: softfloat constant",
    "foreach over a map's variable: float sum",
    "foreach twice: int copy",
    "foreach twice: int sum",
    "foreach twice: int constant",
    "foreach twice: int call",
    "foreach twice: softint copy",
    "foreach twice: softint constant",
    "foreach twice: timeout copy",
    "foreach twice: timeout constant",
    "foreach twice: auto copy",
    "foreach twice: auto constant",
    "foreach twice: int conditional",
    "foreach twice: float constant",
    "foreach twice: float copy",
    "foreach twice: softfloat constant",
    "foreach twice: float sum",
    "foreach in a loop: int copy",
    "foreach in a loop: int sum",
    "foreach in a loop: int constant",
    "foreach in a loop: int call",
    "foreach in a loop: softint copy",
    "foreach in a loop: softint constant",
    "foreach in a loop: timeout copy",
    "foreach in a loop: timeout constant",
    "foreach in a loop: auto copy",
    "foreach in a loop: auto constant",
    "foreach in a loop: int conditional",
    "foreach in a loop: float constant",
    "foreach in a loop: float copy",
    "foreach in a loop: softfloat constant",
    "foreach in a loop: float sum",
    "foreach left with break: int copy",
    "foreach left with break: int sum",
    "foreach left with break: int constant",
    "foreach left with break: int call",
    "foreach left with break: softint copy",
    "foreach left with break: softint constant",
    "foreach left with break: timeout copy",
    "foreach left with break: timeout constant",
    "foreach left with break: auto copy",
    "foreach left with break: auto constant",
    "foreach left with break: int conditional",
    "foreach left with break: float constant",
    "foreach left with break: float copy",
    "foreach left with break: softfloat constant",
    "foreach left with break: float sum",
    "foreach left with an exception: int copy",
    "foreach left with an exception: int sum",
    "foreach left with an exception: int constant",
    "foreach left with an exception: int call",
    "foreach left with an exception: softint copy",
    "foreach left with an exception: softint constant",
    "foreach left with an exception: timeout copy",
    "foreach left with an exception: timeout constant",
    "foreach left with an exception: auto copy",
    "foreach left with an exception: auto constant",
    "foreach left with an exception: int conditional",
    "foreach left with an exception: float constant",
    "foreach left with an exception: float copy",
    "foreach left with an exception: softfloat constant",
    "foreach left with an exception: float sum",
    "map as an argument: int copy",
    "map as an argument: int sum",
    "map as an argument: int constant",
    "map as an argument: int call",
    "map as an argument: softint copy",
    "map as an argument: softint constant",
    "map as an argument: timeout copy",
    "map as an argument: timeout constant",
    "map as an argument: auto copy",
    "map as an argument: auto constant",
    "map as an argument: int conditional",
    "map as an argument: float constant",
    "map as an argument: float copy",
    "map as an argument: softfloat constant",
    "map as an argument: float sum",
    "select and foldl: int copy",
    "select and foldl: int sum",
    "select and foldl: int constant",
    "select and foldl: int call",
    "select and foldl: softint copy",
    "select and foldl: softint constant",
    "select and foldl: timeout copy",
    "select and foldl: timeout constant",
    "select and foldl: auto copy",
    "select and foldl: auto constant",
    "select and foldl: int conditional",
    "select and foldl: float constant",
    "select and foldl: float copy",
    "select and foldl: softfloat constant",
    "select and foldl: float sum",
    "element of a literal: int copy",
    "element of a literal: int sum",
    "element of a literal: int constant",
    "element of a literal: int call",
    "element of a literal: softint copy",
    "element of a literal: softint constant",
    "element of a literal: timeout copy",
    "element of a literal: timeout constant",
    "element of a literal: auto copy",
    "element of a literal: auto constant",
    "element of a literal: int conditional",
    "element of a literal: float constant",
    "element of a literal: float copy",
    "element of a literal: softfloat constant",
    "element of a literal: float sum",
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
        string s = call_function(name, v(), nan());
        if (results.last() != s) {
            results += s;
        }
    }
    printf("%s: %s\n", names[i], results.join("; "));
}
