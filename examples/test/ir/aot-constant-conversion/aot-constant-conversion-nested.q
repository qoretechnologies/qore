#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# loads the module whose constant's initializer can load the module that uses it; run by aot-constant-conversion.qtest

%modern

load_module("AotConstantProvider");

Program p(PO_MODERN);
p.loadModule("AotConstantUser");
p.parse("list<auto> sub get() { return (AotConstantProvider::Provided, AotConstantUser::Read, "
    "AotConstantUser::Referred); }", "user");
printf("values: %y\n", p.callFunction("get"));
