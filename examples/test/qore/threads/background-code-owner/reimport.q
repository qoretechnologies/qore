#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by background-code-owner.qtest with the trace of the initializers: imports a module into Programs that are deleted

%modern

for (int i = 1; i <= 5; ++i) {
    stderr.printf("import %d\n", i);
    Program p(PO_NEW_STYLE);
    p.loadModule("BgNested");
    delete p;
}
printf("DONE\n");
