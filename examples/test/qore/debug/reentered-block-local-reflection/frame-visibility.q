#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%allow-debugger
%no-child-restrictions

# The caller of the reflection functions needs the DEBUGGER domain.  Vary the options of the inspected
# function independently, without attaching a debugger (qore#10241).
sub inspect() {
    hash<auto> frame = get_local_vars(1);
    printf("p=%d plain=%y captured=%d target=%d ", frame.p.value, exists frame.plain_local,
        frame.captured.value, frame.target.value);
    try {
        set_local_var_value(1, "plain_local", 6);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s ", ex.err);
    }
    set_local_var_value(1, "captured", 7);
    set_local_var_value(1, "target", 8);
}

foreach bool allow in (False, True) {
    Program pgm(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
    if (!allow) {
        pgm.disableParseOptions(PO_ALLOW_DEBUGGER);
    }
    pgm.parse("%modern
sub probe(int p, code cb) {
    int plain_local = 3;
    int captured = 4;
    code read = int sub () { return captured; };
    int target = 5;
    reference ref = \\target;
    cb();
    printf(\"values=%d,%d,%d\\n\", plain_local, read(), ref);
}
", "probe");
    pgm.callFunction("probe", 2, \inspect());
    pgm.callFunction("probe", 2, \inspect());
}
