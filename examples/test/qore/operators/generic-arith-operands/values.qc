# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# the operands of operands.q and counters.q (qore#8275): ints in and out of the inline (48-bit) range, NOTHING, floats
# stored inline and as a node (-3e307), and values of every other type

class Plain {
    public {
        int a = 1;
    }
}

const Names = (
    "0", "1", "-1", "7", "-7", "INT48_MAX", "INT48_MIN", "INT48_MAX+1", "INT48_MIN-1", "3037000500", "-3037000500",
    "INT64_MAX", "INT64_MIN", "NOTHING", "0.0", "-0.0", "1.5", "-2.25", "1e300", "-1e300", "nan", "-nan", "inf",
    "-inf", "2^63f", "-3e307", "1.5n", "\"3\"", "\"abc\"", "True", "False", "date", "1D", "list", "hash", "binary",
    "NULL", "object", "char",
);

list<auto> sub operands() {
    return (
        0, 1, -1, 7, -7, 140737488355327, -140737488355328, 140737488355328, -140737488355329, 3037000500,
        -3037000500, 9223372036854775807, -9223372036854775807 - 1, NOTHING, 0.0, -0.0, 1.5, -2.25, 1e300, -1e300,
        @nan@, -@nan@, @inf@, -@inf@, 9223372036854775808.0, -3e307, 1.5n, "3", "abc", True, False,
        2026-01-02T03:04:05Z, 1D, (1, 2), {"a": 1}, <0102>, NULL, new Plain(), chr(65)[0],
    );
}
