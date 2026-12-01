#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# the calls of many-arg-calls.qtest (qore#5728): calls of more than 16 arguments, whose arguments the IR interpreter
# counts and passes in the thread's scratch storage, give the same results and release their arguments in the same
# order in every execution mode

%modern

# the destructions, in order
list<string> log = ();

class R {
    public {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        log += name;
    }
}

#! makes a call of 17 arguments while an argument of a call is released (qore#5728: the release runs while the counts
#! of the caller's arguments are taken)
class Nested inherits R {
    constructor(string name) : R(name) {
    }

    destructor() {
        log += name + ":" + names17(new R("n1"), new R("n2"), new R("n3"), new R("n4"), new R("n5"), new R("n6"),
            new R("n7"), new R("n8"), new R("n9"), new R("n10"), new R("n11"), new R("n12"), new R("n13"),
            new R("n14"), new R("n15"), new R("n16"), new R("n17"));
    }
}

string sub names17(R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14, R a15,
        R a16, R a17) {
    return a1.name + a9.name + a17.name;
}

#! a call of 12 arguments: in the thread's scratch storage, counted by a scan
string sub names12(R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12) {
    return a1.name + a12.name;
}

string sub any17(auto a1, auto a2, auto a3, auto a4, auto a5, auto a6, auto a7, auto a8, auto a9, auto a10, auto a11,
        auto a12, auto a13, auto a14, auto a15, auto a16, auto a17) {
    return sprintf("%y", (a1, a2, a3, a16, a17));
}

int sub sum32(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12,
        int a13, int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24,
        int a25, int a26, int a27, int a28, int a29, int a30, int a31, int a32) {
    return a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10 + a11 + a12 + a13 + a14 + a15 + a16 + a17 + a18 + a19
        + a20 + a21 + a22 + a23 + a24 + a25 + a26 + a27 + a28 + a29 + a30 + a31 + a32;
}

#! recursion: every level passes 17 arguments, objects among them, and sums the levels below
int sub rec17(int depth, R r, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12,
        int a13, int a14, int a15, int a16, int a17) {
    if (!depth) {
        return a17;
    }
    return a3 + rec17(depth - 1, new R("rec" + depth), a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16,
        a17 + 1);
}

#! recursion of 32 arguments, deep enough to grow the scratch storage past its first block
int sub rec32(int depth, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12,
        int a13, int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24,
        int a25, int a26, int a27, int a28, int a29, int a30, int a31, int a32) {
    if (!depth) {
        return sum32(a2, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20, a21,
            a22, a23, a24, a25, a26, a27, a28, a29, a30, a31, a32);
    }
    return 1 + rec32(depth - 1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20,
        a21, a22, a23, a24, a25, a26, a27, a28, a29, a30, a31, a32);
}

#! recursion of 256 arguments, deep enough that the scratch storage grows past the size that it keeps when it is empty
#! again (1 MB), which frees its blocks then
int sub rec256(int depth, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12,
        int a13, int a14, int a15, int a16, int a17, int a18, int a19, int a20, int a21, int a22, int a23, int a24,
        int a25, int a26, int a27, int a28, int a29, int a30, int a31, int a32, int a33, int a34, int a35, int a36,
        int a37, int a38, int a39, int a40, int a41, int a42, int a43, int a44, int a45, int a46, int a47, int a48,
        int a49, int a50, int a51, int a52, int a53, int a54, int a55, int a56, int a57, int a58, int a59, int a60,
        int a61, int a62, int a63, int a64, int a65, int a66, int a67, int a68, int a69, int a70, int a71, int a72,
        int a73, int a74, int a75, int a76, int a77, int a78, int a79, int a80, int a81, int a82, int a83, int a84,
        int a85, int a86, int a87, int a88, int a89, int a90, int a91, int a92, int a93, int a94, int a95, int a96,
        int a97, int a98, int a99, int a100, int a101, int a102, int a103, int a104, int a105, int a106, int a107,
        int a108, int a109, int a110, int a111, int a112, int a113, int a114, int a115, int a116, int a117, int a118,
        int a119, int a120, int a121, int a122, int a123, int a124, int a125, int a126, int a127, int a128, int a129,
        int a130, int a131, int a132, int a133, int a134, int a135, int a136, int a137, int a138, int a139, int a140,
        int a141, int a142, int a143, int a144, int a145, int a146, int a147, int a148, int a149, int a150, int a151,
        int a152, int a153, int a154, int a155, int a156, int a157, int a158, int a159, int a160, int a161, int a162,
        int a163, int a164, int a165, int a166, int a167, int a168, int a169, int a170, int a171, int a172, int a173,
        int a174, int a175, int a176, int a177, int a178, int a179, int a180, int a181, int a182, int a183, int a184,
        int a185, int a186, int a187, int a188, int a189, int a190, int a191, int a192, int a193, int a194, int a195,
        int a196, int a197, int a198, int a199, int a200, int a201, int a202, int a203, int a204, int a205, int a206,
        int a207, int a208, int a209, int a210, int a211, int a212, int a213, int a214, int a215, int a216, int a217,
        int a218, int a219, int a220, int a221, int a222, int a223, int a224, int a225, int a226, int a227, int a228,
        int a229, int a230, int a231, int a232, int a233, int a234, int a235, int a236, int a237, int a238, int a239,
        int a240, int a241, int a242, int a243, int a244, int a245, int a246, int a247, int a248, int a249, int a250,
        int a251, int a252, int a253, int a254, int a255, int a256) {
    if (!depth) {
        return a2 + a256;
    }
    return 1 + rec256(depth - 1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20,
        a21, a22, a23, a24, a25, a26, a27, a28, a29, a30, a31, a32, a33, a34, a35, a36, a37, a38, a39, a40, a41, a42,
        a43, a44, a45, a46, a47, a48, a49, a50, a51, a52, a53, a54, a55, a56, a57, a58, a59, a60, a61, a62, a63, a64,
        a65, a66, a67, a68, a69, a70, a71, a72, a73, a74, a75, a76, a77, a78, a79, a80, a81, a82, a83, a84, a85, a86,
        a87, a88, a89, a90, a91, a92, a93, a94, a95, a96, a97, a98, a99, a100, a101, a102, a103, a104, a105, a106, a107,
        a108, a109, a110, a111, a112, a113, a114, a115, a116, a117, a118, a119, a120, a121, a122, a123, a124, a125,
        a126, a127, a128, a129, a130, a131, a132, a133, a134, a135, a136, a137, a138, a139, a140, a141, a142, a143,
        a144, a145, a146, a147, a148, a149, a150, a151, a152, a153, a154, a155, a156, a157, a158, a159, a160, a161,
        a162, a163, a164, a165, a166, a167, a168, a169, a170, a171, a172, a173, a174, a175, a176, a177, a178, a179,
        a180, a181, a182, a183, a184, a185, a186, a187, a188, a189, a190, a191, a192, a193, a194, a195, a196, a197,
        a198, a199, a200, a201, a202, a203, a204, a205, a206, a207, a208, a209, a210, a211, a212, a213, a214, a215,
        a216, a217, a218, a219, a220, a221, a222, a223, a224, a225, a226, a227, a228, a229, a230, a231, a232, a233,
        a234, a235, a236, a237, a238, a239, a240, a241, a242, a243, a244, a245, a246, a247, a248, a249, a250, a251,
        a252, a253, a254, a255, a256);
}

string sub throw17(R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14, R a15,
        R a16, R a17) {
    throw "CALLEE-ERROR", a17.name;
}

string sub fail(string name) {
    throw "ARG-ERROR", name;
}

code sub capture17(int a1, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10, int a11, int a12,
        int a13, int a14, int a15, int a16, R a17) {
    return string sub (string s) { return s + a17.name + (a1 + a16); };
}

class C {
    public {
        string tag;
    }

    constructor(string tag) {
        self.tag = tag;
    }

    string m17(R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14, R a15,
            R a16, R a17) {
        return tag + a1.name + a17.name;
    }

    string selfCall() {
        return m17(new R("s1"), new R("s2"), new R("s3"), new R("s4"), new R("s5"), new R("s6"), new R("s7"),
            new R("s8"), new R("s9"), new R("s10"), new R("s11"), new R("s12"), new R("s13"), new R("s14"),
            new R("s15"), new R("s16"), new R("s17"));
    }

    static string s17(R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14,
            R a15, R a16, R a17) {
        return "static" + a1.name + a17.name;
    }
}

sub show(string label, auto v) {
    printf("%s: %y log: %y\n", label, v, log);
    log = ();
}

sub run_cases() {
    # temporaries given as arguments: released after the call, last argument first, in every mode
    show("temporaries", names17(new R("t1"), new R("t2"), new R("t3"), new R("t4"), new R("t5"), new R("t6"),
        new R("t7"), new R("t8"), new R("t9"), new R("t10"), new R("t11"), new R("t12"), new R("t13"), new R("t14"),
        new R("t15"), new R("t16"), new R("t17")));

    # a call of 12 arguments, temporaries and a local given twice
    show("12 temporaries", names12(new R("w1"), new R("w2"), new R("w3"), new R("w4"), new R("w5"), new R("w6"),
        new R("w7"), new R("w8"), new R("w9"), new R("w10"), new R("w11"), new R("w12")));
    {
        R r("l12");
        show("12 with a local", names12(r, new R("y2"), new R("y3"), new R("y4"), new R("y5"), new R("y6"),
            new R("y7"), new R("y8"), new R("y9"), new R("y10"), new R("y11"), r));
    }

    # one local given many times, with temporaries between: the local's object stays, the temporaries are released
    {
        R r("local");
        show("same local", names17(r, new R("x2"), r, new R("x4"), r, r, r, r, r, r, r, r, r, r, r, new R("x16"), r));
        show("same local kept", r.name);
    }

    # one temporary given many times
    show("same temporary", any17(new R("dup"), 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17));
    {
        string s = "s" + 1;
        show("same string", any17(s, s, s, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, s, s));
    }

    # a destructor of an argument that makes a call of 17 arguments
    show("nested in release", names17(new R("o1"), new R("o2"), new R("o3"), new R("o4"), new R("o5"), new R("o6"),
        new R("o7"), new R("o8"), new R("o9"), new R("o10"), new R("o11"), new R("o12"), new R("o13"), new R("o14"),
        new R("o15"), new R("o16"), new Nested("nest")));
}

sub run_more() {
    # calls of 17 arguments as arguments of a call of 17 arguments
    show("nested args", any17(names17(new R("a"), new R("b"), new R("c"), new R("d"), new R("e"), new R("f"),
        new R("g"), new R("h"), new R("i"), new R("j"), new R("k"), new R("l"), new R("m"), new R("n"), new R("o"),
        new R("p"), new R("q")), 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
        sum32(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
            29, 30, 31, 32)));

    # an exception raised by the callee: the arguments are released
    try {
        throw17(new R("e1"), new R("e2"), new R("e3"), new R("e4"), new R("e5"), new R("e6"), new R("e7"),
            new R("e8"), new R("e9"), new R("e10"), new R("e11"), new R("e12"), new R("e13"), new R("e14"),
            new R("e15"), new R("e16"), new R("e17"));
    } catch (hash<ExceptionInfo> ex) {
        show("callee exception", ex.err + " " + ex.desc);
    }

    # an exception raised by the evaluation of an argument: the arguments evaluated before are released
    try {
        names17(new R("v1"), new R("v2"), new R("v3"), new R("v4"), new R("v5"), new R("v6"), new R("v7"),
            new R("v8"), new R("v9"), new R("v10"), new R("v11"), new R("v12"), new R("v13"), new R("v14"),
            new R(fail("v15")), new R("v16"), new R("v17"));
    } catch (hash<ExceptionInfo> ex) {
        show("argument exception", ex.err + " " + ex.desc);
    }

    # recursion
    show("recursion", rec17(20, new R("rec0"), 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 100));
    show("deep recursion", rec32(300, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22,
        23, 24, 25, 26, 27, 28, 29, 30, 31, 32));

    show("deepest recursion", rec256(540, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22,
        23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50,
        51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78,
        79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104,
        105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126,
        127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
        149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170,
        171, 172, 173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192,
        193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214,
        215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236,
        237, 238, 239, 240, 241, 242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256));

    # a closure that captures an argument keeps it after the call
    code c = capture17(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, new R("captured"));
    show("closure made", "-");
    show("closure call", c("x"));
    remove c;
    show("closure released", "-");

    # closure calls and call references of 17 arguments
    code cl = string sub (R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14,
            R a15, R a16, R a17) {
        return "closure" + a1.name + a17.name;
    };
    show("closure args", cl(new R("c1"), new R("c2"), new R("c3"), new R("c4"), new R("c5"), new R("c6"),
        new R("c7"), new R("c8"), new R("c9"), new R("c10"), new R("c11"), new R("c12"), new R("c13"), new R("c14"),
        new R("c15"), new R("c16"), new R("c17")));
    code ref = \names17();
    show("call reference", ref(new R("f1"), new R("f2"), new R("f3"), new R("f4"), new R("f5"), new R("f6"),
        new R("f7"), new R("f8"), new R("f9"), new R("f10"), new R("f11"), new R("f12"), new R("f13"), new R("f14"),
        new R("f15"), new R("f16"), new R("f17")));

    # methods
    C o("obj");
    show("method", o.m17(new R("m1"), new R("m2"), new R("m3"), new R("m4"), new R("m5"), new R("m6"), new R("m7"),
        new R("m8"), new R("m9"), new R("m10"), new R("m11"), new R("m12"), new R("m13"), new R("m14"), new R("m15"),
        new R("m16"), new R("m17")));
    show("self call", o.selfCall());
    show("static method", C::s17(new R("z1"), new R("z2"), new R("z3"), new R("z4"), new R("z5"), new R("z6"),
        new R("z7"), new R("z8"), new R("z9"), new R("z10"), new R("z11"), new R("z12"), new R("z13"), new R("z14"),
        new R("z15"), new R("z16"), new R("z17")));
}

# twice, so that the second runs reuse what the first took
for (int i = 0; i < 2; ++i) {
    printf("round %d\n", i);
    run_cases();
    run_more();
}

# threads: each has its own scratch storage
{
    Counter cnt(4);
    list<int> results = (0, 0, 0, 0);
    Mutex m();
    for (int t = 0; t < 4; ++t) {
        background sub (int t) {
            on_exit cnt.dec();
            int sum = 0;
            for (int i = 0; i < 200; ++i) {
                sum += rec32(10, t, i, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
                    25, 26, 27, 28, 29, 30, 31, 32);
            }
            m.lock();
            on_exit m.unlock();
            results[t] = sum;
        }(t);
    }
    cnt.waitForZero();
    printf("threads: %y\n", results);
}
log = ();
printf("done\n");
