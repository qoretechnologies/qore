#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# calls of methods resolved when they are parsed whose fast entries return a native int, float or bool, made on an
# object of their class and on an object of a subclass whose overrides return strings (see
# JitMethodFastEntryFallbackResult.qtest)

%modern

class K {
    int m(int x) {
        return x + 1;
    }

    float f(float x) {
        return x * 2.0;
    }

    bool b(int x) {
        return x > 0;
    }
}

class KO inherits K {
    auto m(int x) {
        return "e" + x;
    }

    auto f(float x) {
        return "f" + x;
    }

    auto b(int x) {
        return "b" + x;
    }
}

sub call_m(K k, int x) {
    auto v = k.m(x);
    printf("  m: %y\n", v);
}

sub call_f(K k, float x) {
    auto v = k.f(x);
    printf("  f: %y\n", v);
}

sub call_b(K k, int x) {
    auto v = k.b(x);
    printf("  b: %y\n", v);
}

# the first run compiles the functions after their calls; the next ones run native code in the jit mode
for (int i = 0; i < 3; ++i) {
    foreach K k in ((new K(), new KO())) {
        printf("%s %d:\n", k.className(), i);
        call_m(k, i);
        call_f(k, i);
        call_b(k, i);
    }
}
