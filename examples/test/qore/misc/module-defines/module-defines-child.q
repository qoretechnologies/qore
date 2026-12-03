#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the cases of module-defines.qtest (qore#5810): loads DefineProbe in the way given as the argument, in a process of its
# own (a module is parsed once in a process), from a Program that defines DefineProbeHost, and prints
# "<way>: host=<bool> own=<bool> builtin=<bool>"
%modern
%allow-injection
%define DefineProbeHost

string sub result(Program p) {
    return sprintf("host=%y own=%y builtin=%y", p.callFunction("DefineProbe::sees_host"),
        p.callFunction("DefineProbe::sees_own"), p.callFunction("DefineProbe::sees_builtin"));
}

string how = ARGV[0] ?? "requires";
Program p(PO_NEW_STYLE);
# the module's container for loadApplyToUserModule(), declared here: a declared object is deleted when its scope ends
Program container(PO_NEW_STYLE);
switch (how) {
    # the module's own container, as for %requires
    case "requires":
        p.define("DefineProbeHost", True);
        p.parse("%requires DefineProbe\n", "requires");
        break;
    # load_module() in the Program that defines it
    case "load_module":
        p.define("DefineProbeHost", True);
        p.parse("sub load() { load_module(\"DefineProbe\"); }", "load_module");
        p.callFunction("load");
        break;
    # Program::loadModule()
    case "loadModule":
        p.define("DefineProbeHost", True);
        p.loadModule("DefineProbe");
        break;
    # Program::loadApplyToUserModule(): the given Program is the module's container, and its defines are the
    # container's own; the apply consumes the container, and the module is then loaded by a Program that does not
    # define it
    case "loadApply":
        container.define("DefineProbeHost", True);
        container.loadApplyToUserModule("DefineProbe");
        p.parse("%requires DefineProbe\n", "loadApply");
        break;
    default:
        throw "BAD-CASE", sprintf("unknown case %y", how);
}
printf("%s: %s\n", how, result(p));
