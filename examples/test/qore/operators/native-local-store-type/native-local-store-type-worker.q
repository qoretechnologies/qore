# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# assigns an int, a float or a bool that an untyped variable or a call gives to a local variable of another of these
# types and prints the value or the error of each assignment, which native-local-store-type.qtest checks
%modern

auto sub id(auto v) {
    return v;
}

auto sub init_int_int() {
    auto a = 7;
    int q = a;
    return q;
}

auto sub store_int_int() {
    int v = 7;
    auto a = v;
    int q = 1;
    q = a;
    return q;
}

auto sub call_int_int() {
    int q = id(7);
    return q;
}

auto sub call_store_int_int() {
    int q = 1;
    q = id(7);
    return q;
}

auto sub init_int_bool() {
    auto a = 7;
    bool q = a;
    return q;
}

auto sub store_int_bool() {
    int v = 7;
    auto a = v;
    bool q = False;
    q = a;
    return q;
}

auto sub call_int_bool() {
    bool q = id(7);
    return q;
}

auto sub call_store_int_bool() {
    bool q = False;
    q = id(7);
    return q;
}

auto sub init_int_float() {
    auto a = 7;
    float q = a;
    return q;
}

auto sub store_int_float() {
    int v = 7;
    auto a = v;
    float q = 1.5;
    q = a;
    return q;
}

auto sub call_int_float() {
    float q = id(7);
    return q;
}

auto sub call_store_int_float() {
    float q = 1.5;
    q = id(7);
    return q;
}

auto sub init_bool_int() {
    auto a = True;
    int q = a;
    return q;
}

auto sub store_bool_int() {
    bool v = True;
    auto a = v;
    int q = 1;
    q = a;
    return q;
}

auto sub call_bool_int() {
    int q = id(True);
    return q;
}

auto sub call_store_bool_int() {
    int q = 1;
    q = id(True);
    return q;
}

auto sub init_bool_bool() {
    auto a = True;
    bool q = a;
    return q;
}

auto sub store_bool_bool() {
    bool v = True;
    auto a = v;
    bool q = False;
    q = a;
    return q;
}

auto sub call_bool_bool() {
    bool q = id(True);
    return q;
}

auto sub call_store_bool_bool() {
    bool q = False;
    q = id(True);
    return q;
}

auto sub init_bool_float() {
    auto a = True;
    float q = a;
    return q;
}

auto sub store_bool_float() {
    bool v = True;
    auto a = v;
    float q = 1.5;
    q = a;
    return q;
}

auto sub call_bool_float() {
    float q = id(True);
    return q;
}

auto sub call_store_bool_float() {
    float q = 1.5;
    q = id(True);
    return q;
}

auto sub init_float_int() {
    auto a = 2.5;
    int q = a;
    return q;
}

auto sub store_float_int() {
    float v = 2.5;
    auto a = v;
    int q = 1;
    q = a;
    return q;
}

auto sub call_float_int() {
    int q = id(2.5);
    return q;
}

auto sub call_store_float_int() {
    int q = 1;
    q = id(2.5);
    return q;
}

auto sub init_float_bool() {
    auto a = 2.5;
    bool q = a;
    return q;
}

auto sub store_float_bool() {
    float v = 2.5;
    auto a = v;
    bool q = False;
    q = a;
    return q;
}

auto sub call_float_bool() {
    bool q = id(2.5);
    return q;
}

auto sub call_store_float_bool() {
    bool q = False;
    q = id(2.5);
    return q;
}

auto sub init_float_float() {
    auto a = 2.5;
    float q = a;
    return q;
}

auto sub store_float_float() {
    float v = 2.5;
    auto a = v;
    float q = 1.5;
    q = a;
    return q;
}

auto sub call_float_float() {
    float q = id(2.5);
    return q;
}

auto sub call_store_float_float() {
    float q = 1.5;
    q = id(2.5);
    return q;
}

# the target keeps its value when the assignment is refused
auto sub refused() {
    float f = 2.5;
    auto a = f;
    int q = 1;
    try {
        q = a;
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s %d", ex.err, q);
    }
    return q;
}

# the soft types convert the value
auto sub soft_int() {
    float f = 2.5;
    auto a = f;
    softint q = a;
    return q;
}
auto sub soft_float() {
    bool b = True;
    auto a = b;
    softfloat q = a;
    return q;
}
auto sub soft_bool() {
    int i = 1766550000000000;
    auto a = i;
    softbool q = a;
    return q;
}

sub show(string name, code c) {
    try {
        auto v = c();
        printf("%s: %s %y\n", name, v.type(), v);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", name, ex.err);
    }
}

show("init_int_int", \init_int_int());
show("store_int_int", \store_int_int());
show("call_int_int", \call_int_int());
show("call_store_int_int", \call_store_int_int());
show("init_int_bool", \init_int_bool());
show("store_int_bool", \store_int_bool());
show("call_int_bool", \call_int_bool());
show("call_store_int_bool", \call_store_int_bool());
show("init_int_float", \init_int_float());
show("store_int_float", \store_int_float());
show("call_int_float", \call_int_float());
show("call_store_int_float", \call_store_int_float());
show("init_bool_int", \init_bool_int());
show("store_bool_int", \store_bool_int());
show("call_bool_int", \call_bool_int());
show("call_store_bool_int", \call_store_bool_int());
show("init_bool_bool", \init_bool_bool());
show("store_bool_bool", \store_bool_bool());
show("call_bool_bool", \call_bool_bool());
show("call_store_bool_bool", \call_store_bool_bool());
show("init_bool_float", \init_bool_float());
show("store_bool_float", \store_bool_float());
show("call_bool_float", \call_bool_float());
show("call_store_bool_float", \call_store_bool_float());
show("init_float_int", \init_float_int());
show("store_float_int", \store_float_int());
show("call_float_int", \call_float_int());
show("call_store_float_int", \call_store_float_int());
show("init_float_bool", \init_float_bool());
show("store_float_bool", \store_float_bool());
show("call_float_bool", \call_float_bool());
show("call_store_float_bool", \call_store_float_bool());
show("init_float_float", \init_float_float());
show("store_float_float", \store_float_float());
show("call_float_float", \call_float_float());
show("call_store_float_float", \call_store_float_float());
show("refused", \refused());
show("soft_int", \soft_int());
show("soft_float", \soft_float());
show("soft_bool", \soft_bool());
