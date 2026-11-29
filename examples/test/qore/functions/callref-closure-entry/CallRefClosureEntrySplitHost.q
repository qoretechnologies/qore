#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls of the closures of the separated module CallRefClosureEntrySplit (qore#5578 A2): its results must be those of
# the module loaded from its source.

%modern
%requires CallRefClosureEntrySplit

int sub host_loop(code<int(int)> f, int n, int seed) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        seed = f(seed);
        sum += seed;
    }
    return sum;
}

printf("%d %d %y\n", host_loop(split_adder(3), 200, 7), split_apply(split_adder(5), 200, 7), split_float()(1.5));
