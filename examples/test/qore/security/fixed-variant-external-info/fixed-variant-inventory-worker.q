#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of the inventory tests of the builtin variants that fixed calls check against the calling code
# (fixed-variant-inventory.qtest and the tests of the modules): ARGV[0] is the name of a library module whose run()
# calls each variant with a fixed call and returns the error of each call or "ran"; a restricted, sandboxed Program
# that calls the module must be refused each one, an unrestricted Program none; prints one "<kind>/<key>=ok" line per
# check, or the expected and the actual result

%modern
%no-child-restrictions

string module_name = ARGV[0];

#! the kinds of calling Programs
const Kinds = {
    # restricted from external information, with a sandbox that allows the file system and the network
    "sandboxed": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": True},
    # also refused uncontrolled APIs
    "lockdown": {"po": PO_NO_EXTERNAL_INFO | PO_NO_UNCONTROLLED_APIS, "sandboxed": True},
    "unrestricted": {"po": 0, "sandboxed": False},
};

list<string> results = ();
int count = -1;

sub check(string key, bool ok, auto actual) {
    results += ok ? key + "=ok" : sprintf("%s=unexpected %y", key, actual);
}

foreach hash<auto> kind in (Kinds.pairIterator()) {
    Program p(PO_MODERN | kind.value.po);
    if (kind.value.sandboxed) {
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(sprintf("%%requires %s\nhash<string, string> sub run() { return %s::run(); }\n", module_name,
        module_name), "fixed-variant-inventory-caller");
    hash<string, string> r = p.callFunction("run");
    foreach hash<auto> i in (r.pairIterator()) {
        bool refused = i.value == "INVALID-FUNCTION-ACCESS";
        check(kind.key + "/" + i.key, kind.value.po ? refused : !refused, i.value);
    }
    # every kind calls every variant
    if (count < 0) {
        count = r.size();
    }
    check(kind.key + "/cases", r.size() == count && count > 0, r.size());
}

map printf("%s\n", $1), results;
