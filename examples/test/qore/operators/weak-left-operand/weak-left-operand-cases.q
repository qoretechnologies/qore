%modern
%allow-weak-references
# the cases of weak-left-operand.qtest: the left operand of an operator, or an earlier argument of a call, is read
# from a variable that holds a weak reference to an object, and the right operand (a later argument) clears the weak
# reference and the last strong reference to the object: the object is destroyed during the right operand, and the
# operator still uses it, which must not free its memory before the operator is done (qore#9249); see
# design/temporary-lifetime.md
#
# Each case prints the destruction of its object, the mark of a right operand made of assignments, which runs after
# the destruction, and the value of the operator; the forms are each operator with each right operand.  The left
# operand of a form whose operator holds the value of ?:, ??, ?* or a cast is given a right operand without a mark:
# the IR interpreter and native code hold such a value with a reference of their own until the operator returns

# Copyright (C) 2026 Qore Technologies, s.r.o.

class E {
    public {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    destructor() {
        printf("  dtor %s\n", n);
    }
}

class M {
    static auto m2(auto a, auto b) {
        return 1;
    }
}

# reading the member that a reference refers to runs memberGate(), which runs the closure
class MemberGate {
    public {
        code fn;
    }

    constructor(code fn) {
        self.fn = fn;
    }

    auto memberGate(string name) {
        return fn();
    }
}

int sub mark5(string t) {
    printf("  mark %s\n", t);
    return 5;
}

auto sub arg2(auto a, auto b) {
    return 1;
}

# identical reference
sub r00(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w === r;
    printf("  value %y; w %y\n", v, w);
}
# not identical reference
sub r01(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w !== r;
    printf("  value %y; w %y\n", v, w);
}
# equals reference
sub r02(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w == r;
    printf("  value %y; w %y\n", v, w);
}
# not equals reference
sub r03(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w != r;
    printf("  value %y; w %y\n", v, w);
}
# less reference
sub r04(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w < r;
    printf("  value %y; w %y\n", v, w);
}
# greater reference
sub r05(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w > r;
    printf("  value %y; w %y\n", v, w);
}
# less or equal reference
sub r06(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w <= r;
    printf("  value %y; w %y\n", v, w);
}
# greater or equal reference
sub r07(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w >= r;
    printf("  value %y; w %y\n", v, w);
}
# compare reference
sub r08(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w <=> r;
    printf("  value %y; w %y\n", v, w);
}
# plus reference
sub r09(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w + r;
    printf("  value %y; w %y\n", v, w);
}
# minus reference
sub r10(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w - r;
    printf("  value %y; w %y\n", v, w);
}
# multiply reference
sub r11(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w * r;
    printf("  value %y; w %y\n", v, w);
}
# divide reference
sub r12(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w / r;
    printf("  value %y; w %y\n", v, w);
}
# modulo reference
sub r13(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w % r;
    printf("  value %y; w %y\n", v, w);
}
# bitwise and reference
sub r14(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w & r;
    printf("  value %y; w %y\n", v, w);
}
# bitwise or reference
sub r15(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w | r;
    printf("  value %y; w %y\n", v, w);
}
# bitwise xor reference
sub r16(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w ^ r;
    printf("  value %y; w %y\n", v, w);
}
# shift left reference
sub r17(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w << r;
    printf("  value %y; w %y\n", v, w);
}
# shift right reference
sub r18(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w >> r;
    printf("  value %y; w %y\n", v, w);
}
# logical and reference
sub r19(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w && r;
    printf("  value %y; w %y\n", v, w);
}
# ternary reference
sub r20(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w ? r : 0;
    printf("  value %y; w %y\n", v, w);
}
# ternary operand reference
sub r21(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (w ? w : 0) + r;
    printf("  value %y; w %y\n", v, w);
}
# coalesce operand reference
sub r22(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (w ?? 0) + r;
    printf("  value %y; w %y\n", v, w);
}
# value coalesce operand reference
sub r23(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (w ?* 0) + r;
    printf("  value %y; w %y\n", v, w);
}
# cast operand reference
sub r24(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = cast<E>(w) == r;
    printf("  value %y; w %y\n", v, w);
}
# string plus reference
sub r25(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = w + "x" + r;
    printf("  value %y; w %y\n", v, w);
}
# regex reference
sub r26(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (w =~ /x/) + r;
    printf("  value %y; w %y\n", v, w);
}
# instanceof reference
sub r27(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (w instanceof E) + r;
    printf("  value %y; w %y\n", v, w);
}
# exists reference
sub r28(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = (exists w) + r;
    printf("  value %y; w %y\n", v, w);
}
# function argument reference
sub r29(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = arg2(w, r);
    printf("  value %y; w %y\n", v, w);
}
# method argument reference
sub r30(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = M::m2(w, r);
    printf("  value %y; w %y\n", v, w);
}
# inlist reference
sub r31(string t) {
    auto o = new E(t); auto w := o; MemberGate gt(int sub () { o = NOTHING; w = NOTHING; return 5; });
    reference r = \gt.prop;
    auto v = inlist(w, r);
    printf("  value %y; w %y\n", v, w);
}
# identical closure
sub c00(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w === clr();
    printf("  value %y; w %y\n", v, w);
}
# not identical closure
sub c01(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w !== clr();
    printf("  value %y; w %y\n", v, w);
}
# equals closure
sub c02(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w == clr();
    printf("  value %y; w %y\n", v, w);
}
# not equals closure
sub c03(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w != clr();
    printf("  value %y; w %y\n", v, w);
}
# less closure
sub c04(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w < clr();
    printf("  value %y; w %y\n", v, w);
}
# greater closure
sub c05(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w > clr();
    printf("  value %y; w %y\n", v, w);
}
# less or equal closure
sub c06(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w <= clr();
    printf("  value %y; w %y\n", v, w);
}
# greater or equal closure
sub c07(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w >= clr();
    printf("  value %y; w %y\n", v, w);
}
# compare closure
sub c08(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w <=> clr();
    printf("  value %y; w %y\n", v, w);
}
# plus closure
sub c09(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w + clr();
    printf("  value %y; w %y\n", v, w);
}
# minus closure
sub c10(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w - clr();
    printf("  value %y; w %y\n", v, w);
}
# multiply closure
sub c11(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w * clr();
    printf("  value %y; w %y\n", v, w);
}
# divide closure
sub c12(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w / clr();
    printf("  value %y; w %y\n", v, w);
}
# modulo closure
sub c13(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w % clr();
    printf("  value %y; w %y\n", v, w);
}
# bitwise and closure
sub c14(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w & clr();
    printf("  value %y; w %y\n", v, w);
}
# bitwise or closure
sub c15(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w | clr();
    printf("  value %y; w %y\n", v, w);
}
# bitwise xor closure
sub c16(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w ^ clr();
    printf("  value %y; w %y\n", v, w);
}
# shift left closure
sub c17(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w << clr();
    printf("  value %y; w %y\n", v, w);
}
# shift right closure
sub c18(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w >> clr();
    printf("  value %y; w %y\n", v, w);
}
# logical and closure
sub c19(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w && clr();
    printf("  value %y; w %y\n", v, w);
}
# ternary closure
sub c20(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w ? clr() : 0;
    printf("  value %y; w %y\n", v, w);
}
# ternary operand closure
sub c21(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (w ? w : 0) + clr();
    printf("  value %y; w %y\n", v, w);
}
# coalesce operand closure
sub c22(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (w ?? 0) + clr();
    printf("  value %y; w %y\n", v, w);
}
# value coalesce operand closure
sub c23(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (w ?* 0) + clr();
    printf("  value %y; w %y\n", v, w);
}
# cast operand closure
sub c24(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = cast<E>(w) == clr();
    printf("  value %y; w %y\n", v, w);
}
# string plus closure
sub c25(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = w + "x" + clr();
    printf("  value %y; w %y\n", v, w);
}
# regex closure
sub c26(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (w =~ /x/) + clr();
    printf("  value %y; w %y\n", v, w);
}
# instanceof closure
sub c27(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (w instanceof E) + clr();
    printf("  value %y; w %y\n", v, w);
}
# exists closure
sub c28(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = (exists w) + clr();
    printf("  value %y; w %y\n", v, w);
}
# function argument closure
sub c29(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = arg2(w, clr());
    printf("  value %y; w %y\n", v, w);
}
# method argument closure
sub c30(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = M::m2(w, clr());
    printf("  value %y; w %y\n", v, w);
}
# inlist closure
sub c31(string t) {
    auto o = new E(t); auto w := o; code clr = int sub () { o = NOTHING; w = NOTHING; return 5; };
    auto v = inlist(w, clr());
    printf("  value %y; w %y\n", v, w);
}
# identical assignment
sub a00(string t) {
    auto o = new E(t); auto w := o;
    auto v = w === ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# not identical assignment
sub a01(string t) {
    auto o = new E(t); auto w := o;
    auto v = w !== ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# equals assignment
sub a02(string t) {
    auto o = new E(t); auto w := o;
    auto v = w == ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# not equals assignment
sub a03(string t) {
    auto o = new E(t); auto w := o;
    auto v = w != ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# less assignment
sub a04(string t) {
    auto o = new E(t); auto w := o;
    auto v = w < ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# greater assignment
sub a05(string t) {
    auto o = new E(t); auto w := o;
    auto v = w > ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# less or equal assignment
sub a06(string t) {
    auto o = new E(t); auto w := o;
    auto v = w <= ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# greater or equal assignment
sub a07(string t) {
    auto o = new E(t); auto w := o;
    auto v = w >= ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# compare assignment
sub a08(string t) {
    auto o = new E(t); auto w := o;
    auto v = w <=> ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# plus assignment
sub a09(string t) {
    auto o = new E(t); auto w := o;
    auto v = w + ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# minus assignment
sub a10(string t) {
    auto o = new E(t); auto w := o;
    auto v = w - ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# multiply assignment
sub a11(string t) {
    auto o = new E(t); auto w := o;
    auto v = w * ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# divide assignment
sub a12(string t) {
    auto o = new E(t); auto w := o;
    auto v = w / ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# modulo assignment
sub a13(string t) {
    auto o = new E(t); auto w := o;
    auto v = w % ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# bitwise and assignment
sub a14(string t) {
    auto o = new E(t); auto w := o;
    auto v = w & ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# bitwise or assignment
sub a15(string t) {
    auto o = new E(t); auto w := o;
    auto v = w | ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# bitwise xor assignment
sub a16(string t) {
    auto o = new E(t); auto w := o;
    auto v = w ^ ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# shift left assignment
sub a17(string t) {
    auto o = new E(t); auto w := o;
    auto v = w << ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# shift right assignment
sub a18(string t) {
    auto o = new E(t); auto w := o;
    auto v = w >> ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# logical and assignment
sub a19(string t) {
    auto o = new E(t); auto w := o;
    auto v = w && ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# ternary assignment
sub a20(string t) {
    auto o = new E(t); auto w := o;
    auto v = w ? ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t)) : 0;
    printf("  value %y; w %y\n", v, w);
}
# ternary operand assignment
sub a21(string t) {
    auto o = new E(t); auto w := o;
    auto v = (w ? w : 0) + ((o = NOTHING) ?? (w = NOTHING) ?? 5);
    printf("  value %y; w %y\n", v, w);
}
# coalesce operand assignment
sub a22(string t) {
    auto o = new E(t); auto w := o;
    auto v = (w ?? 0) + ((o = NOTHING) ?? (w = NOTHING) ?? 5);
    printf("  value %y; w %y\n", v, w);
}
# value coalesce operand assignment
sub a23(string t) {
    auto o = new E(t); auto w := o;
    auto v = (w ?* 0) + ((o = NOTHING) ?? (w = NOTHING) ?? 5);
    printf("  value %y; w %y\n", v, w);
}
# cast operand assignment
sub a24(string t) {
    auto o = new E(t); auto w := o;
    auto v = cast<E>(w) == ((o = NOTHING) ?? (w = NOTHING) ?? 5);
    printf("  value %y; w %y\n", v, w);
}
# string plus assignment
sub a25(string t) {
    auto o = new E(t); auto w := o;
    auto v = w + "x" + ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# regex assignment
sub a26(string t) {
    auto o = new E(t); auto w := o;
    auto v = (w =~ /x/) + ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# instanceof assignment
sub a27(string t) {
    auto o = new E(t); auto w := o;
    auto v = (w instanceof E) + ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# exists assignment
sub a28(string t) {
    auto o = new E(t); auto w := o;
    auto v = (exists w) + ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t));
    printf("  value %y; w %y\n", v, w);
}
# function argument assignment
sub a29(string t) {
    auto o = new E(t); auto w := o;
    auto v = arg2(w, ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t)));
    printf("  value %y; w %y\n", v, w);
}
# method argument assignment
sub a30(string t) {
    auto o = new E(t); auto w := o;
    auto v = M::m2(w, ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t)));
    printf("  value %y; w %y\n", v, w);
}
# inlist assignment
sub a31(string t) {
    auto o = new E(t); auto w := o;
    auto v = inlist(w, ((o = NOTHING) ?? (w = NOTHING) ?? mark5(t)));
    printf("  value %y; w %y\n", v, w);
}

# the right operand raises an exception after it destroyed the object: the frame is left while the load of the left
# operand holds the object's memory
sub x_exception(string t) {
    auto o = new E(t); auto w := o;
    try {
        auto v = w + ((o = NOTHING) ?? (w = NOTHING) ?? throw_after(t));
        printf("  value %y\n", v);
    } catch (hash<ExceptionInfo> ex) {
        printf("  ! %s %s\n", ex.err, ex.desc);
    }
}

# the exception leaves the function that made the load, whose frame ends while the load holds the object's memory
sub x_escape(string t) {
    auto o = new E(t); auto w := o;
    auto v = w + ((o = NOTHING) ?? (w = NOTHING) ?? throw_after(t));
    printf("  value %y\n", v);
}

sub x_escape_caller(string t) {
    try {
        x_escape(t);
    } catch (hash<ExceptionInfo> ex) {
        printf("  ! %s %s\n", ex.err, ex.desc);
    }
}

int sub throw_after(string t) {
    throw "X", t;
}

# a load in a loop: each iteration keeps the memory of its own object
sub x_loop(string t) {
    list<int> sums = ();
    for (int i = 0; i < 3; ++i) {
        auto o = new E(t + "-" + i); auto w := o;
        push sums, w + ((o = NOTHING) ?? (w = NOTHING) ?? i);
    }
    printf("  sums %y\n", sums);
}

const Cases = {
    "identical reference": \r00(),
    "not identical reference": \r01(),
    "equals reference": \r02(),
    "not equals reference": \r03(),
    "less reference": \r04(),
    "greater reference": \r05(),
    "less or equal reference": \r06(),
    "greater or equal reference": \r07(),
    "compare reference": \r08(),
    "plus reference": \r09(),
    "minus reference": \r10(),
    "multiply reference": \r11(),
    "divide reference": \r12(),
    "modulo reference": \r13(),
    "bitwise and reference": \r14(),
    "bitwise or reference": \r15(),
    "bitwise xor reference": \r16(),
    "shift left reference": \r17(),
    "shift right reference": \r18(),
    "logical and reference": \r19(),
    "ternary reference": \r20(),
    "ternary operand reference": \r21(),
    "coalesce operand reference": \r22(),
    "value coalesce operand reference": \r23(),
    "cast operand reference": \r24(),
    "string plus reference": \r25(),
    "regex reference": \r26(),
    "instanceof reference": \r27(),
    "exists reference": \r28(),
    "function argument reference": \r29(),
    "method argument reference": \r30(),
    "inlist reference": \r31(),
    "identical closure": \c00(),
    "not identical closure": \c01(),
    "equals closure": \c02(),
    "not equals closure": \c03(),
    "less closure": \c04(),
    "greater closure": \c05(),
    "less or equal closure": \c06(),
    "greater or equal closure": \c07(),
    "compare closure": \c08(),
    "plus closure": \c09(),
    "minus closure": \c10(),
    "multiply closure": \c11(),
    "divide closure": \c12(),
    "modulo closure": \c13(),
    "bitwise and closure": \c14(),
    "bitwise or closure": \c15(),
    "bitwise xor closure": \c16(),
    "shift left closure": \c17(),
    "shift right closure": \c18(),
    "logical and closure": \c19(),
    "ternary closure": \c20(),
    "ternary operand closure": \c21(),
    "coalesce operand closure": \c22(),
    "value coalesce operand closure": \c23(),
    "cast operand closure": \c24(),
    "string plus closure": \c25(),
    "regex closure": \c26(),
    "instanceof closure": \c27(),
    "exists closure": \c28(),
    "function argument closure": \c29(),
    "method argument closure": \c30(),
    "inlist closure": \c31(),
    "identical assignment": \a00(),
    "not identical assignment": \a01(),
    "equals assignment": \a02(),
    "not equals assignment": \a03(),
    "less assignment": \a04(),
    "greater assignment": \a05(),
    "less or equal assignment": \a06(),
    "greater or equal assignment": \a07(),
    "compare assignment": \a08(),
    "plus assignment": \a09(),
    "minus assignment": \a10(),
    "multiply assignment": \a11(),
    "divide assignment": \a12(),
    "modulo assignment": \a13(),
    "bitwise and assignment": \a14(),
    "bitwise or assignment": \a15(),
    "bitwise xor assignment": \a16(),
    "shift left assignment": \a17(),
    "shift right assignment": \a18(),
    "logical and assignment": \a19(),
    "ternary assignment": \a20(),
    "ternary operand assignment": \a21(),
    "coalesce operand assignment": \a22(),
    "value coalesce operand assignment": \a23(),
    "cast operand assignment": \a24(),
    "string plus assignment": \a25(),
    "regex assignment": \a26(),
    "instanceof assignment": \a27(),
    "exists assignment": \a28(),
    "function argument assignment": \a29(),
    "method argument assignment": \a30(),
    "inlist assignment": \a31(),
    "exception": \x_exception(),
    "exception escape": \x_escape_caller(),
    "loop": \x_loop(),
};

# each case runs in three rounds through a call reference: with synchronous compilation (QORE_JIT_SYNC_COMPILE),
# the first call of a function through a call reference runs on the IR tier and compiles the function when it returns,
# so with JIT and tiered execution the first round runs the IR interpreter and the others native code
for (int round = 0; round < 3; ++round) {
    foreach hash<auto> c in (Cases.pairIterator()) {
        printf("%s %d:\n", c.key, round);
        c.value(sprintf("%s%d", (c.key.split(" ")).join("-"), round));
    }
}
