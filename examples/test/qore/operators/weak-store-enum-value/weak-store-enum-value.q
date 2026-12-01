# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# weak (:=) and opaque (@=) stores of enum values and of opaque references (see ../weak-store-enum-value.qtest)

%modern
%allow-weak-references
%allow-opaque-references

enum FpE { A = 1, B = 2 }

# top-level locals
FpE e = FpE::A;
FpE a := e;
auto b @= e;
printf("top-level: a=%y b=%y e=%y\n", a, b, e);

# the stores repeated: each one that releases the enum value once too often brings its declaration closer to being
# freed while it is still used
sub repeated(int n) {
    FpE src = FpE::B;
    for (int i = 0; i < n; ++i) {
        FpE w := src;
        auto o @= src;
        if (w != FpE::B || o != FpE::B) {
            printf("repeated: wrong value at %d: %y %y\n", i, w, o);
        }
    }
    printf("repeated: %d stores, src=%y\n", n, src);
}
repeated(100);

# the stores in a function, of a value given as an argument
string sub stores(FpE v) {
    FpE w := v;
    auto o @= v;
    return sprintf("w=%y o=%y v=%y", w, o, v);
}
printf("function: %s\n", stores(FpE::A));

# a weak store of a value that is an opaque reference: the value has no node of its own either
hash<auto> h = {"k": 1};
auto oref @= h;
auto wref := oref;
printf("opaque reference: wref=%y oref=%y\n", wref, oref);

# the enum values are still usable at the end, and the declaration is released once at exit
printf("end: %y %y\n", FpE::A, FpE::B);
