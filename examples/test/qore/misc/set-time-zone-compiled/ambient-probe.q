# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
%modern
%no-child-restrictions
%requires TzAmbient
%requires TzLiteralOrder

sub probe() {
    printf("%y %y %y\n", TzAmbient::dates(), TzLiteralOrder::before(), TzLiteralOrder::after());
    printf("%y\n", TzAmbient::containers());
}

probe();
probe();

# The same loaded module can also be called from a Program with a different zone.
Program p(PO_NEW_STYLE);
p.parse("%set-time-zone Europe/Prague\n%requires TzAmbient\nlist<date> sub values() { return TzAmbient::dates(); }",
    "child");
printf("%y\n", p.callFunction("values"));
