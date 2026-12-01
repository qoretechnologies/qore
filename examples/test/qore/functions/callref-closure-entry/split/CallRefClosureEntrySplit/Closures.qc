# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

public namespace CallRefClosureEntrySplit {
#! returns a leaf closure with a captured int that its creator also calls directly
public code<int(int)> sub split_adder(int k) {
    code<int(int)> f = int sub (int v) { return v + k; };
    # a direct call of the closure in its creator
    int check = f(1);
    if (check != k + 1) {
        throw "SPLIT-ERROR", sprintf("%d", check);
    }
    return f;
}

#! returns a leaf closure without captured variables
public code<float(float)> sub split_float() {
    return float sub (float v) { return 100.0 - v; };
}

#! loops over a closure
public int sub split_apply(code<int(int)> f, int n, int seed) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        seed = f(seed);
        sum += seed;
    }
    return sum;
}
}
