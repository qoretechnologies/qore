#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-isolation.qtest: loads the isomod test modules named in its arguments in that order, then
# prints for each module a line with its name, the result of its version() and of its isolated(), and whether Qore
# isolates a module that declares it in this process (isolation_expected() of a module that is not isolated)

%new-style
%require-types
%strict-args
%enable-all-warnings

const Namespaces = {
    "isomoda": "IsoModA",
    "isomodb": "IsoModB",
    "isomodc": "IsoModC",
};

foreach string mod in (ARGV) {
    load_module(mod);
}

# a module that is not isolated: isomodb is
*string plain = (select ARGV, $1 != "isomodb")[0];
*bool expected = plain ? call_function(Namespaces{plain} + "::isolation_expected") : NOTHING;
foreach string mod in (ARGV) {
    string ns = Namespaces{mod};
    printf("%s %d %y %y\n", mod, call_function(ns + "::version"), call_function(ns + "::isolated"), expected);
}
