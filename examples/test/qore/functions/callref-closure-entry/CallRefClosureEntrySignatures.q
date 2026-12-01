#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Closures of many signatures called through references (qore#5578 A2, from the AOTClosureSignatureProof test of the
# performance work): exact and soft int, optional, auto and enum parameters and returns, floats, no and two
# parameters, called with full-width ints, NOTHING, strings and enum values; in a program compiled with qcc, the calls
# that the closures' call-reference entries take and the ones that the generic call path makes must give the AST
# interpreter's results.  Prints one line for each value.

%modern

enum SignatureNumber : int { Seven = 7, Wide = 1125899906842624, }

code<int(int)> sub signatureExactFactory() {
    return int sub (int value) { return value; };
}
code<int(int)> sub signatureCapturedFactory(int offset) {
    return int sub (int value) { return value + offset; };
}
code<int(softint)> sub signatureSoftParameterFactory() {
    return int sub (softint value) { return value; };
}
code<softint(int)> sub signatureSoftReturnFactory() {
    return softint sub (int value) { return value; };
}
code<int(*int)> sub signatureOptionalParameterFactory() {
    return int sub (*int value) { return value ?? 17; };
}
code<*int(int)> sub signatureOptionalReturnFactory() {
    return *int sub (int value) { return value; };
}
code<auto(int)> sub signatureAutoReturnFactory() {
    return auto sub (int value) { return value; };
}
code<int(auto)> sub signatureAutoParameterFactory() {
    return int sub (auto value) { return int(value); };
}
code<SignatureNumber(SignatureNumber)> sub signatureEnumFactory() {
    return SignatureNumber sub (SignatureNumber value) { return value; };
}
code<float(float)> sub signatureFloatFactory() {
    return float sub (float value) { return value; };
}
code<int()> sub signatureZeroFactory() {
    return int sub () { return 41; };
}
code<int(int, int)> sub signatureBinaryFactory() {
    return int sub (int left, int right) { return left + right; };
}

int sub signatureExactCall(code<int(int)> callback, int value, int count) {
    int result = 0;
    for (int i = 0; i < count; ++i) {
        result = callback(value);
    }
    return result;
}

auto sub call0(code f) {
    return f();
}

auto sub call1(code f, auto a) {
    return f(a);
}

auto sub call2(code f, auto a, auto b) {
    return f(a, b);
}

string sub show(auto v) {
    return sprintf("%y:%s", v, v.fullType());
}

code<int(int)> exact = signatureExactFactory();
code<int(int)> captured = signatureCapturedFactory(17);
code<int(softint)> soft_parameter = signatureSoftParameterFactory();
code<softint(int)> soft_return = signatureSoftReturnFactory();
code<int(*int)> optional_parameter = signatureOptionalParameterFactory();
code<*int(int)> optional_return = signatureOptionalReturnFactory();
code<auto(int)> auto_return = signatureAutoReturnFactory();
code<int(auto)> auto_parameter = signatureAutoParameterFactory();
code<SignatureNumber(SignatureNumber)> enumeration = signatureEnumFactory();
code<float(float)> floating = signatureFloatFactory();
code<int()> zero = signatureZeroFactory();
code<int(int, int)> binary = signatureBinaryFactory();
foreach int value in ((0, 1, -1, 1125899906842624, -1125899906842624, 9223372036854775807,
        -9223372036854775807 - 1)) {
    list<string> l = ();
    foreach int count in ((0, 1, 16)) {
        push l, sprintf("%d/%d", signatureExactCall(exact, value, count), signatureExactCall(captured, value, count));
    }
    push l, show(call1(soft_parameter, value));
    push l, show(call1(soft_return, value));
    push l, show(call1(optional_parameter, value));
    push l, show(call1(optional_return, value));
    push l, show(call1(auto_return, value));
    push l, show(call1(auto_parameter, value));
    push l, show(call2(binary, value, 31));
    push l, show(call0(zero));
    push l, show(call1(optional_parameter, NOTHING));
    push l, show(call1(soft_parameter, "43"));
    push l, show(call1(auto_parameter, "47"));
    push l, show(call1(floating, 1.25));
    push l, show(call1(floating, -3.0e307));
    push l, show(call1(enumeration, SignatureNumber::Seven));
    push l, show(call1(enumeration, SignatureNumber::Wide));
    printf("%d: %s\n", value, l.join(" "));
}
