#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += -= ++ -- through a reference with the target type int, when the lvalue that the reference names has got a
# value of another type since the reference was made: the operators convert it and do integer arithmetic.  A row stands
# beside its twin ("... twin"), the same code with the type reference<auto>, where the value decides.  Each operator
# shows its own value and then the lvalue.  See ../reference-operators.qtest

%modern

our auto GlobalValue;

string sub show(auto v) {
    return sprintf("%s:%.1f ", v.type(), v.toFloat());
}

# makes the reference while the lvalue holds an int
string sub at(code f, auto v) {
    GlobalValue = 3;
    return f(\GlobalValue, v);
}

string sub add(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r += 1);
    return rv + show(GlobalValue);
}

string sub add_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r += 1);
    return rv + show(GlobalValue);
}

string sub add_all() {
    return at(\add(), 3)
        + at(\add(), 3.5)
        + at(\add(), 3.5n)
        + at(\add(), "3.0")
        + at(\add(), True)
        + at(\add(), NULL)
        + at(\add(), NOTHING);
}

string sub add_twin_all() {
    return at(\add_twin(), 3)
        + at(\add_twin(), 3.5)
        + at(\add_twin(), 3.5n)
        + at(\add_twin(), NOTHING);
}

string sub subtract(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r -= 1);
    return rv + show(GlobalValue);
}

string sub subtract_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r -= 1);
    return rv + show(GlobalValue);
}

string sub subtract_all() {
    return at(\subtract(), 3)
        + at(\subtract(), 3.5)
        + at(\subtract(), 3.5n)
        + at(\subtract(), "3.0")
        + at(\subtract(), True)
        + at(\subtract(), NULL)
        + at(\subtract(), NOTHING);
}

string sub subtract_twin_all() {
    return at(\subtract_twin(), 3)
        + at(\subtract_twin(), 3.5)
        + at(\subtract_twin(), 3.5n)
        + at(\subtract_twin(), NOTHING);
}

string sub pre_increment(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(++r);
    return rv + show(GlobalValue);
}

string sub pre_increment_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(++r);
    return rv + show(GlobalValue);
}

string sub pre_increment_all() {
    return at(\pre_increment(), 3)
        + at(\pre_increment(), 3.5)
        + at(\pre_increment(), 3.5n)
        + at(\pre_increment(), "3.0")
        + at(\pre_increment(), True)
        + at(\pre_increment(), NULL)
        + at(\pre_increment(), NOTHING);
}

string sub pre_increment_twin_all() {
    return at(\pre_increment_twin(), 3)
        + at(\pre_increment_twin(), 3.5)
        + at(\pre_increment_twin(), 3.5n)
        + at(\pre_increment_twin(), NOTHING);
}

string sub post_increment(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r++);
    return rv + show(GlobalValue);
}

string sub post_increment_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r++);
    return rv + show(GlobalValue);
}

string sub post_increment_all() {
    return at(\post_increment(), 3)
        + at(\post_increment(), 3.5)
        + at(\post_increment(), 3.5n)
        + at(\post_increment(), "3.0")
        + at(\post_increment(), True)
        + at(\post_increment(), NULL)
        + at(\post_increment(), NOTHING);
}

string sub post_increment_twin_all() {
    return at(\post_increment_twin(), 3)
        + at(\post_increment_twin(), 3.5)
        + at(\post_increment_twin(), 3.5n)
        + at(\post_increment_twin(), NOTHING);
}

string sub pre_decrement(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(--r);
    return rv + show(GlobalValue);
}

string sub pre_decrement_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(--r);
    return rv + show(GlobalValue);
}

string sub pre_decrement_all() {
    return at(\pre_decrement(), 3)
        + at(\pre_decrement(), 3.5)
        + at(\pre_decrement(), 3.5n)
        + at(\pre_decrement(), "3.0")
        + at(\pre_decrement(), True)
        + at(\pre_decrement(), NULL)
        + at(\pre_decrement(), NOTHING);
}

string sub pre_decrement_twin_all() {
    return at(\pre_decrement_twin(), 3)
        + at(\pre_decrement_twin(), 3.5)
        + at(\pre_decrement_twin(), 3.5n)
        + at(\pre_decrement_twin(), NOTHING);
}

string sub post_decrement(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r--);
    return rv + show(GlobalValue);
}

string sub post_decrement_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r--);
    return rv + show(GlobalValue);
}

string sub post_decrement_all() {
    return at(\post_decrement(), 3)
        + at(\post_decrement(), 3.5)
        + at(\post_decrement(), 3.5n)
        + at(\post_decrement(), "3.0")
        + at(\post_decrement(), True)
        + at(\post_decrement(), NULL)
        + at(\post_decrement(), NOTHING);
}

string sub post_decrement_twin_all() {
    return at(\post_decrement_twin(), 3)
        + at(\post_decrement_twin(), 3.5)
        + at(\post_decrement_twin(), 3.5n)
        + at(\post_decrement_twin(), NOTHING);
}

string sub add_float(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r += 1.5);
    return rv + show(GlobalValue);
}

string sub add_float_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r += 1.5);
    return rv + show(GlobalValue);
}

string sub add_float_all() {
    return at(\add_float(), 3)
        + at(\add_float(), 3.5)
        + at(\add_float(), 3.5n)
        + at(\add_float(), "3.0")
        + at(\add_float(), True)
        + at(\add_float(), NULL)
        + at(\add_float(), NOTHING);
}

string sub add_float_twin_all() {
    return at(\add_float_twin(), 3)
        + at(\add_float_twin(), 3.5)
        + at(\add_float_twin(), 3.5n)
        + at(\add_float_twin(), NOTHING);
}

string sub subtract_float(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r -= 1.5);
    return rv + show(GlobalValue);
}

string sub subtract_float_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    string rv = show(r -= 1.5);
    return rv + show(GlobalValue);
}

string sub subtract_float_all() {
    return at(\subtract_float(), 3)
        + at(\subtract_float(), 3.5)
        + at(\subtract_float(), 3.5n)
        + at(\subtract_float(), "3.0")
        + at(\subtract_float(), True)
        + at(\subtract_float(), NULL)
        + at(\subtract_float(), NOTHING);
}

string sub subtract_float_twin_all() {
    return at(\subtract_float_twin(), 3)
        + at(\subtract_float_twin(), 3.5)
        + at(\subtract_float_twin(), 3.5n)
        + at(\subtract_float_twin(), NOTHING);
}

string sub add_string(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r += "5");
    return rv + show(GlobalValue);
}

string sub add_string_all() {
    return at(\add_string(), 3)
        + at(\add_string(), 3.5)
        + at(\add_string(), 3.5n)
        + at(\add_string(), "3.0")
        + at(\add_string(), True)
        + at(\add_string(), NULL)
        + at(\add_string(), NOTHING);
}

string sub add_true(reference<int> r, auto v) {
    GlobalValue = v;
    string rv = show(r += True);
    return rv + show(GlobalValue);
}

string sub add_true_all() {
    return at(\add_true(), 3)
        + at(\add_true(), 3.5)
        + at(\add_true(), 3.5n)
        + at(\add_true(), "3.0")
        + at(\add_true(), True)
        + at(\add_true(), NULL)
        + at(\add_true(), NOTHING);
}

# += on a string
string sub append() {
    return at(\add(), "5");
}

# the operators as statements, whose value is not used
string sub statements(reference<int> r, auto v) {
    GlobalValue = v;
    r += 1;
    string rv = show(GlobalValue);
    ++r;
    r++;
    rv += show(GlobalValue);
    r -= 1;
    --r;
    r--;
    return rv + show(GlobalValue);
}

string sub statements_all() {
    return at(\statements(), 3) + at(\statements(), 3.5) + at(\statements(), 3.5n);
}

# a local variable that a closure assigns
string sub change_local(reference<int> r, code set) {
    set();
    r += 1;
    string rv = show(r);
    ++r;
    return rv + show(r);
}

string sub local() {
    auto x = 3;
    return change_local(\x, sub () { x = 3.5; });
}

# the value of an operator goes into a variable or a return value of type int; the variable is a plain one, in a loop
string sub assigned(auto v) {
    GlobalValue = 3;
    try {
        return assign_int(\GlobalValue, v);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " " + show(GlobalValue);
    }
}

string sub assign_int(reference<int> r, auto v) {
    GlobalValue = v;
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        int x = (r += 1);
        sum += x;
    }
    return show(sum) + show(GlobalValue);
}

string sub assigned_all() {
    return assigned(3) + assigned(3.5);
}

string sub returned(auto v) {
    GlobalValue = 3;
    try {
        return show(return_int(\GlobalValue, v)) + show(GlobalValue);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " " + show(GlobalValue);
    }
}

int sub return_int(reference<int> r, auto v) {
    GlobalValue = v;
    return ++r;
}

string sub returned_all() {
    return returned(3) + returned(3.5);
}

# += on a string
string sub append_twin() {
    return at(\add_twin(), "5");
}

# the operators as statements, whose value is not used
string sub statements_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    r += 1;
    string rv = show(GlobalValue);
    ++r;
    r++;
    rv += show(GlobalValue);
    r -= 1;
    --r;
    r--;
    return rv + show(GlobalValue);
}

string sub statements_twin_all() {
    return at(\statements_twin(), 3) + at(\statements_twin(), 3.5) + at(\statements_twin(), 3.5n);
}

# a local variable that a closure assigns
string sub change_local_twin(reference<auto> r, code set) {
    set();
    r += 1;
    string rv = show(r);
    ++r;
    return rv + show(r);
}

string sub local_twin() {
    auto x = 3;
    return change_local_twin(\x, sub () { x = 3.5; });
}

# the value of an operator goes into a variable or a return value of type int; the variable is a plain one, in a loop
string sub assigned_twin(auto v) {
    GlobalValue = 3;
    try {
        return assign_int_twin(\GlobalValue, v);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " " + show(GlobalValue);
    }
}

string sub assign_int_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        int x = (r += 1);
        sum += x;
    }
    return show(sum) + show(GlobalValue);
}

string sub assigned_twin_all() {
    return assigned_twin(3) + assigned_twin(3.5);
}

string sub returned_twin(auto v) {
    GlobalValue = 3;
    try {
        return show(return_int_twin(\GlobalValue, v)) + show(GlobalValue);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " " + show(GlobalValue);
    }
}

int sub return_int_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return ++r;
}

string sub returned_twin_all() {
    return returned_twin(3) + returned_twin(3.5);
}

# r = r + 1, *= and /= take the value as it is
string sub by_value(reference<int> r) {
    GlobalValue = 3.5;
    r = r + 1;
    string rv = show(GlobalValue);
    GlobalValue = 3.5;
    rv += show(r *= 2);
    GlobalValue = 3.0;
    rv += show(r /= 2);
    return rv + show(GlobalValue);
}

string sub by_value_all() {
    GlobalValue = 3;
    return by_value(\GlobalValue);
}

string sub by_value_twin(reference<auto> r) {
    GlobalValue = 3.5;
    r = r + 1;
    string rv = show(GlobalValue);
    GlobalValue = 3.5;
    rv += show(r *= 2);
    GlobalValue = 3.0;
    rv += show(r /= 2);
    return rv + show(GlobalValue);
}

string sub by_value_twin_all() {
    GlobalValue = 3;
    return by_value_twin(\GlobalValue);
}

# an lvalue declared *int that has no value
our *int GlobalOptional;

string sub at_optional(code f) {
    GlobalOptional = 3;
    return f(\GlobalOptional);
}

string sub add_optional(reference<int> r) {
    GlobalOptional = NOTHING;
    string rv = show(r += 1.5);
    GlobalOptional = NOTHING;
    rv += show(r += "5");
    GlobalOptional = NOTHING;
    rv += show(r += True);
    return rv + show(GlobalOptional);
}

string sub optional() {
    return at_optional(\add_optional());
}

# a variable declared int that has no value; the reference is a variable of the same function
string sub no_value() {
    int n;
    reference<int> r = \n;
    string rv = show(r += 1.5);
    int n2;
    reference<int> r2 = \n2;
    rv += show(r2 += "5");
    int n3;
    reference<int> r3 = \n3;
    rv += show(r3 += True);
    return rv + show(n) + show(n2) + show(n3);
}

# an lvalue declared as a union
our union<int, float> GlobalUnion;

string sub at_union(code f) {
    GlobalUnion = 3;
    return f(\GlobalUnion);
}

string sub change_union(reference<int> r) {
    string rv = show(r -= 1.5);
    GlobalUnion = 3.5;
    rv += show(r -= 1.5);
    rv += show(r += 1.5);
    return rv + show(GlobalUnion);
}

string sub change_union_twin(reference<auto> r) {
    string rv = show(r -= 1.5);
    GlobalUnion = 3.5;
    rv += show(r -= 1.5);
    rv += show(r += 1.5);
    return rv + show(GlobalUnion);
}

string sub union_value() {
    return at_union(\change_union());
}

string sub union_value_twin() {
    return at_union(\change_union_twin());
}

# runs a row three times: with QORE_IR_THRESHOLD=1 and QORE_JIT_THRESHOLD=1, its later calls run as native code in the
# jit mode
sub row(string label, code c) {
    string first = c();
    for (int i = 1; i < 3; ++i) {
        string again = c();
        if (again != first) {
            printf("%s: CALL %d DIFFERS: %s\n", label, i + 1, trim(again));
        }
    }
    printf("%s: %s\n", label, trim(first));
}

row("r += 1", \add_all());
row("r += 1, twin", \add_twin_all());
row("r -= 1", \subtract_all());
row("r -= 1, twin", \subtract_twin_all());
row("++r", \pre_increment_all());
row("++r, twin", \pre_increment_twin_all());
row("r++", \post_increment_all());
row("r++, twin", \post_increment_twin_all());
row("--r", \pre_decrement_all());
row("--r, twin", \pre_decrement_twin_all());
row("r--", \post_decrement_all());
row("r--, twin", \post_decrement_twin_all());
row("r += 1.5", \add_float_all());
row("r += 1.5, twin", \add_float_twin_all());
row("r -= 1.5", \subtract_float_all());
row("r -= 1.5, twin", \subtract_float_twin_all());
row("r += \"5\"", \add_string_all());
row("r += True", \add_true_all());
row("+= on a string", \append());
row("+= on a string, twin", \append_twin());
row("statements", \statements_all());
row("statements, twin", \statements_twin_all());
row("local variable", \local());
row("local variable, twin", \local_twin());
row("int x = (r += 1)", \assigned_all());
row("int x = (r += 1), twin", \assigned_twin_all());
row("return ++r", \returned_all());
row("return ++r, twin", \returned_twin_all());
row("r = r + 1, *= and /=", \by_value_all());
row("r = r + 1, *= and /=, twin", \by_value_twin_all());
row("*int without a value", \optional());
row("int without a value", \no_value());
row("union<int, float>", \union_value());
row("union<int, float>, twin", \union_value_twin());
