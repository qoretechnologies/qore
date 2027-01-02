#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# / == != < <= > >= through a reference<int> and a reference<float>, and == != through a reference<bool>, when
# the lvalue that the reference names has got a value of another type since the reference was made: the operators
# convert the value and make the operation of the declared type.  A row stands beside its twin ("... twin"), the
# same code with the type reference<auto>, where the value decides.  See ../reference-operators.qtest

%modern

our auto GlobalValue;

string sub show(auto v) {
    return sprintf("%s:%.2f ", v.type(), v.toFloat());
}

# makes the reference while the lvalue holds a value of the declared type
string sub at(code f, auto start, auto v) {
    GlobalValue = start;
    try {
        return f(\GlobalValue, v);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " ";
    }
}

string sub divide(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r / 2);
}

string sub divide_all() {
    return at(\divide(), 3, 3.5)
        + at(\divide(), 3, 3.5n)
        + at(\divide(), 3, "3.0")
        + at(\divide(), 3, True)
        + at(\divide(), 3, NULL)
        + at(\divide(), 3, NOTHING);
}

string sub divide_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r / 2);
}

string sub divide_twin_all() {
    return at(\divide_twin(), 3, 3.5)
        + at(\divide_twin(), 3, 3.5n);
}

string sub divide_by(reference<int> r, auto v) {
    GlobalValue = v;
    return show(6 / r);
}

string sub divide_by_all() {
    return at(\divide_by(), 3, 3.5)
        + at(\divide_by(), 3, 3.5n)
        + at(\divide_by(), 3, "3.0")
        + at(\divide_by(), 3, True)
        + at(\divide_by(), 3, NULL)
        + at(\divide_by(), 3, NOTHING);
}

string sub divide_by_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(6 / r);
}

string sub divide_by_twin_all() {
    return at(\divide_by_twin(), 3, 3.5)
        + at(\divide_by_twin(), 3, 3.5n);
}

string sub equal(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r == 3);
}

string sub equal_all() {
    return at(\equal(), 3, 3.5)
        + at(\equal(), 3, 3.5n)
        + at(\equal(), 3, "3.0")
        + at(\equal(), 3, True)
        + at(\equal(), 3, NULL)
        + at(\equal(), 3, NOTHING);
}

string sub equal_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r == 3);
}

string sub equal_twin_all() {
    return at(\equal_twin(), 3, 3.5)
        + at(\equal_twin(), 3, 3.5n);
}

string sub equal_right(reference<int> r, auto v) {
    GlobalValue = v;
    return show(3 == r);
}

string sub equal_right_all() {
    return at(\equal_right(), 3, 3.5)
        + at(\equal_right(), 3, 3.5n)
        + at(\equal_right(), 3, "3.0")
        + at(\equal_right(), 3, True)
        + at(\equal_right(), 3, NULL)
        + at(\equal_right(), 3, NOTHING);
}

string sub equal_right_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(3 == r);
}

string sub equal_right_twin_all() {
    return at(\equal_right_twin(), 3, 3.5)
        + at(\equal_right_twin(), 3, 3.5n);
}

string sub not_equal(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r != 3);
}

string sub not_equal_all() {
    return at(\not_equal(), 3, 3.5)
        + at(\not_equal(), 3, 3.5n)
        + at(\not_equal(), 3, "3.0")
        + at(\not_equal(), 3, True)
        + at(\not_equal(), 3, NULL)
        + at(\not_equal(), 3, NOTHING);
}

string sub not_equal_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r != 3);
}

string sub not_equal_twin_all() {
    return at(\not_equal_twin(), 3, 3.5)
        + at(\not_equal_twin(), 3, 3.5n);
}

string sub equal_zero(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r == 0);
}

string sub equal_zero_all() {
    return at(\equal_zero(), 3, 3.5)
        + at(\equal_zero(), 3, 3.5n)
        + at(\equal_zero(), 3, "3.0")
        + at(\equal_zero(), 3, True)
        + at(\equal_zero(), 3, NULL)
        + at(\equal_zero(), 3, NOTHING);
}

string sub equal_zero_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r == 0);
}

string sub equal_zero_twin_all() {
    return at(\equal_zero_twin(), 3, 3.5)
        + at(\equal_zero_twin(), 3, 3.5n);
}

string sub less_right(reference<int> r, auto v) {
    GlobalValue = v;
    return show(3 < r);
}

string sub less_right_all() {
    return at(\less_right(), 3, 3.5)
        + at(\less_right(), 3, 3.5n)
        + at(\less_right(), 3, "3.0")
        + at(\less_right(), 3, True)
        + at(\less_right(), 3, NULL)
        + at(\less_right(), 3, NOTHING);
}

string sub less_right_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(3 < r);
}

string sub less_right_twin_all() {
    return at(\less_right_twin(), 3, 3.5)
        + at(\less_right_twin(), 3, 3.5n);
}

string sub less_or_equal(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r <= 3);
}

string sub less_or_equal_all() {
    return at(\less_or_equal(), 3, 3.5)
        + at(\less_or_equal(), 3, 3.5n)
        + at(\less_or_equal(), 3, "3.0")
        + at(\less_or_equal(), 3, True)
        + at(\less_or_equal(), 3, NULL)
        + at(\less_or_equal(), 3, NOTHING);
}

string sub less_or_equal_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r <= 3);
}

string sub less_or_equal_twin_all() {
    return at(\less_or_equal_twin(), 3, 3.5)
        + at(\less_or_equal_twin(), 3, 3.5n);
}

string sub greater(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r > 3);
}

string sub greater_all() {
    return at(\greater(), 3, 3.5)
        + at(\greater(), 3, 3.5n)
        + at(\greater(), 3, "3.0")
        + at(\greater(), 3, True)
        + at(\greater(), 3, NULL)
        + at(\greater(), 3, NOTHING);
}

string sub greater_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r > 3);
}

string sub greater_twin_all() {
    return at(\greater_twin(), 3, 3.5)
        + at(\greater_twin(), 3, 3.5n);
}

string sub greater_or_equal_right(reference<int> r, auto v) {
    GlobalValue = v;
    return show(3 >= r);
}

string sub greater_or_equal_right_all() {
    return at(\greater_or_equal_right(), 3, 3.5)
        + at(\greater_or_equal_right(), 3, 3.5n)
        + at(\greater_or_equal_right(), 3, "3.0")
        + at(\greater_or_equal_right(), 3, True)
        + at(\greater_or_equal_right(), 3, NULL)
        + at(\greater_or_equal_right(), 3, NOTHING);
}

string sub greater_or_equal_right_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(3 >= r);
}

string sub greater_or_equal_right_twin_all() {
    return at(\greater_or_equal_right_twin(), 3, 3.5)
        + at(\greater_or_equal_right_twin(), 3, 3.5n);
}

string sub equal_float(reference<int> r, auto v) {
    GlobalValue = v;
    return show(r == 3.0);
}

string sub equal_float_all() {
    return at(\equal_float(), 3, 3.5)
        + at(\equal_float(), 3, 3.5n)
        + at(\equal_float(), 3, "3.0")
        + at(\equal_float(), 3, True)
        + at(\equal_float(), 3, NULL)
        + at(\equal_float(), 3, NOTHING);
}

string sub equal_float_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r == 3.0);
}

string sub equal_float_twin_all() {
    return at(\equal_float_twin(), 3, 3.5)
        + at(\equal_float_twin(), 3, 3.5n);
}

string sub float_divide(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r / 2);
}

string sub float_divide_all() {
    return at(\float_divide(), 3.0, 3)
        + at(\float_divide(), 3.0, 3.5n)
        + at(\float_divide(), 3.0, "3.0")
        + at(\float_divide(), 3.0, True)
        + at(\float_divide(), 3.0, NULL)
        + at(\float_divide(), 3.0, NOTHING);
}

string sub float_divide_by(reference<float> r, auto v) {
    GlobalValue = v;
    return show(7 / r);
}

string sub float_divide_by_all() {
    return at(\float_divide_by(), 3.0, 3)
        + at(\float_divide_by(), 3.0, 3.5n)
        + at(\float_divide_by(), 3.0, "3.0")
        + at(\float_divide_by(), 3.0, True)
        + at(\float_divide_by(), 3.0, NULL)
        + at(\float_divide_by(), 3.0, NOTHING);
}

string sub float_equal(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r == 3);
}

string sub float_equal_all() {
    return at(\float_equal(), 3.0, 3)
        + at(\float_equal(), 3.0, 3.5n)
        + at(\float_equal(), 3.0, "3.0")
        + at(\float_equal(), 3.0, True)
        + at(\float_equal(), 3.0, NULL)
        + at(\float_equal(), 3.0, NOTHING);
}

string sub float_not_equal(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r != 3.0);
}

string sub float_not_equal_all() {
    return at(\float_not_equal(), 3.0, 3)
        + at(\float_not_equal(), 3.0, 3.5n)
        + at(\float_not_equal(), 3.0, "3.0")
        + at(\float_not_equal(), 3.0, True)
        + at(\float_not_equal(), 3.0, NULL)
        + at(\float_not_equal(), 3.0, NOTHING);
}

string sub float_less(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r < 3.5);
}

string sub float_less_all() {
    return at(\float_less(), 3.0, 3)
        + at(\float_less(), 3.0, 3.5n)
        + at(\float_less(), 3.0, "3.0")
        + at(\float_less(), 3.0, True)
        + at(\float_less(), 3.0, NULL)
        + at(\float_less(), 3.0, NOTHING);
}

string sub float_less_or_equal(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r <= 3.0);
}

string sub float_less_or_equal_all() {
    return at(\float_less_or_equal(), 3.0, 3)
        + at(\float_less_or_equal(), 3.0, 3.5n)
        + at(\float_less_or_equal(), 3.0, "3.0")
        + at(\float_less_or_equal(), 3.0, True)
        + at(\float_less_or_equal(), 3.0, NULL)
        + at(\float_less_or_equal(), 3.0, NOTHING);
}

string sub float_less_right(reference<float> r, auto v) {
    GlobalValue = v;
    return show(3.0 < r);
}

string sub float_less_right_all() {
    return at(\float_less_right(), 3.0, 3)
        + at(\float_less_right(), 3.0, 3.5n)
        + at(\float_less_right(), 3.0, "3.0")
        + at(\float_less_right(), 3.0, True)
        + at(\float_less_right(), 3.0, NULL)
        + at(\float_less_right(), 3.0, NOTHING);
}

string sub float_greater_or_equal(reference<float> r, auto v) {
    GlobalValue = v;
    return show(r >= 3.5);
}

string sub float_greater_or_equal_all() {
    return at(\float_greater_or_equal(), 3.0, 3)
        + at(\float_greater_or_equal(), 3.0, 3.5n)
        + at(\float_greater_or_equal(), 3.0, "3.0")
        + at(\float_greater_or_equal(), 3.0, True)
        + at(\float_greater_or_equal(), 3.0, NULL)
        + at(\float_greater_or_equal(), 3.0, NOTHING);
}

string sub bool_equal(reference<bool> r, auto v) {
    GlobalValue = v;
    return show(r == True);
}

string sub bool_equal_all() {
    return at(\bool_equal(), True, 3)
        + at(\bool_equal(), True, 0)
        + at(\bool_equal(), True, "")
        + at(\bool_equal(), True, NOTHING)
        + at(\bool_equal(), True, NULL);
}

string sub bool_equal_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r == True);
}

string sub bool_equal_twin_all() {
    return at(\bool_equal_twin(), True, 3)
        + at(\bool_equal_twin(), True, 0);
}

string sub bool_equal_false(reference<bool> r, auto v) {
    GlobalValue = v;
    return show(r == False);
}

string sub bool_equal_false_all() {
    return at(\bool_equal_false(), True, 3)
        + at(\bool_equal_false(), True, 0)
        + at(\bool_equal_false(), True, "")
        + at(\bool_equal_false(), True, NOTHING)
        + at(\bool_equal_false(), True, NULL);
}

string sub bool_equal_false_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(r == False);
}

string sub bool_equal_false_twin_all() {
    return at(\bool_equal_false_twin(), True, 3)
        + at(\bool_equal_false_twin(), True, 0);
}

string sub bool_not_equal(reference<bool> r, auto v) {
    GlobalValue = v;
    return show(True != r);
}

string sub bool_not_equal_all() {
    return at(\bool_not_equal(), True, 3)
        + at(\bool_not_equal(), True, 0)
        + at(\bool_not_equal(), True, "")
        + at(\bool_not_equal(), True, NOTHING)
        + at(\bool_not_equal(), True, NULL);
}

string sub bool_not_equal_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show(True != r);
}

string sub bool_not_equal_twin_all() {
    return at(\bool_not_equal_twin(), True, 3)
        + at(\bool_not_equal_twin(), True, 0);
}

string sub sum(reference<int> r, auto v) {
    GlobalValue = v;
    return show((r + 1) == 4);
}

string sub conditions(reference<int> r, auto v) {
    GlobalValue = v;
    int n = 0;
    if (r == 3) {
        n += 1;
    }
    n += r <= 3 ? 10 : 20;
    for (int i = 0; r > 3 && i < 3; ++i) {
        n += 100;
    }
    return show(n);
}

string sub cases(reference<int> r, auto v) {
    GlobalValue = v;
    switch (r) {
        case > 3:
            return show(4);
        case >= 3:
            return show(3);
    }
    return show(0);
}

string sub sum_all() {
    return at(\sum(), 3, 3.5)
        + at(\sum(), 3, 3.5n)
        + at(\sum(), 3, "3.0")
        + at(\sum(), 3, True)
        + at(\sum(), 3, NULL)
        + at(\sum(), 3, NOTHING);
}

string sub conditions_all() {
    return at(\conditions(), 3, 3.5)
        + at(\conditions(), 3, 3.5n)
        + at(\conditions(), 3, "3.0")
        + at(\conditions(), 3, True)
        + at(\conditions(), 3, NULL)
        + at(\conditions(), 3, NOTHING);
}

string sub cases_all() {
    return at(\cases(), 3, 3.5)
        + at(\cases(), 3, 3.5n)
        + at(\cases(), 3, "3.0")
        + at(\cases(), 3, True)
        + at(\cases(), 3, NULL)
        + at(\cases(), 3, NOTHING);
}

string sub sum_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    return show((r + 1) == 4);
}

string sub conditions_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    int n = 0;
    if (r == 3) {
        n += 1;
    }
    n += r <= 3 ? 10 : 20;
    for (int i = 0; r > 3 && i < 3; ++i) {
        n += 100;
    }
    return show(n);
}

string sub cases_twin(reference<auto> r, auto v) {
    GlobalValue = v;
    switch (r) {
        case > 3:
            return show(4);
        case >= 3:
            return show(3);
    }
    return show(0);
}

string sub sum_twin_all() {
    return at(\sum_twin(), 3, 3.5)
        + at(\sum_twin(), 3, 3.5n);
}

string sub conditions_twin_all() {
    return at(\conditions_twin(), 3, 3.5)
        + at(\conditions_twin(), 3, 3.5n);
}

string sub cases_twin_all() {
    return at(\cases_twin(), 3, 3.5)
        + at(\cases_twin(), 3, 3.5n);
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

row("r / 2", \divide_all());
row("r / 2, twin", \divide_twin_all());
row("6 / r", \divide_by_all());
row("6 / r, twin", \divide_by_twin_all());
row("r == 3", \equal_all());
row("r == 3, twin", \equal_twin_all());
row("3 == r", \equal_right_all());
row("3 == r, twin", \equal_right_twin_all());
row("r != 3", \not_equal_all());
row("r != 3, twin", \not_equal_twin_all());
row("r == 0", \equal_zero_all());
row("r == 0, twin", \equal_zero_twin_all());
row("3 < r", \less_right_all());
row("3 < r, twin", \less_right_twin_all());
row("r <= 3", \less_or_equal_all());
row("r <= 3, twin", \less_or_equal_twin_all());
row("r > 3", \greater_all());
row("r > 3, twin", \greater_twin_all());
row("3 >= r", \greater_or_equal_right_all());
row("3 >= r, twin", \greater_or_equal_right_twin_all());
row("r == 3.0", \equal_float_all());
row("r == 3.0, twin", \equal_float_twin_all());
row("float: r / 2", \float_divide_all());
row("float: 7 / r", \float_divide_by_all());
row("float: r == 3", \float_equal_all());
row("float: r != 3.0", \float_not_equal_all());
row("float: r < 3.5", \float_less_all());
row("float: r <= 3.0", \float_less_or_equal_all());
row("float: 3.0 < r", \float_less_right_all());
row("float: r >= 3.5", \float_greater_or_equal_all());
row("bool: r == True", \bool_equal_all());
row("bool: r == True, twin", \bool_equal_twin_all());
row("bool: r == False", \bool_equal_false_all());
row("bool: r == False, twin", \bool_equal_false_twin_all());
row("bool: True != r", \bool_not_equal_all());
row("bool: True != r, twin", \bool_not_equal_twin_all());
row("(r + 1) == 4", \sum_all());
row("conditions", \conditions_all());
row("switch", \cases_all());
row("(r + 1) == 4, twin", \sum_twin_all());
row("conditions, twin", \conditions_twin_all());
row("switch, twin", \cases_twin_all());
