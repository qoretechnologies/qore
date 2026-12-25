#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the program of static-method-class.qtest in one file; the test also compiles its three files on their own

%modern
%exec-class StaticMethodClassProgram
%include callee.qc
%include caller.qc
%include rows.qc

class StaticMethodClassProgram {
    constructor() {
        main();
    }
}
