%modern
# calls of functions of many int parameters (qore#5728): L=one, eight, sixteen, seventeen, thirtytwo (a call of 1,
# 8, 16, 17, 32 arguments: up to 8, the IR interpreter passes them in its C++ frame, and up to 16 it counts their
# slots by a scan); N iterations
int sub f(int a) { return a + 1; }
int sub f1(int a1) {
    return a1 + a1;
}
int sub f8(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8) {
    return a1 + a8;
}
int sub f16(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12, int a13,
        int a14, int a15, int a16) {
    return a1 + a16;
}
int sub f17(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12, int a13,
        int a14, int a15, int a16, int a17) {
    return a1 + a17;
}
int sub f32(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12, int a13,
        int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24, int a25,
        int a26, int a27, int a28, int a29, int a30, int a31, int a32) {
    return a1 + a32;
}
int sub run_a1(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f1(i);
    }
    return t;
}
int sub run_a8(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f8(i, i, i, i, i, i, i, i);
    }
    return t;
}
int sub run_a16(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f16(i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i);
    }
    return t;
}
int sub run_a17(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f17(i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i);
    }
    return t;
}
int sub run_a32(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += f32(i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i, i);
    }
    return t;
}
int n = ENV.N.toInt();
switch (ENV.L) {
    case "one": run_a1(n); break;
    case "eight": run_a8(n); break;
    case "sixteen": run_a16(n); break;
    case "seventeen": run_a17(n); break;
    case "thirtytwo": run_a32(n); break;
}
