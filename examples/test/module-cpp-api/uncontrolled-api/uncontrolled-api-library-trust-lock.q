#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the cells of uncontrolled-api-library-trust-lock.qtest (qore#7916), in the execution mode it runs in: for each
# tenant (restricted from uncontrolled APIs, an unrestricted control) and way to apply the library module, prints
# "<tenant>|<cell>|<result>"; the test runs it with this directory in the module path, so that its modules are
# library code
%modern
%no-child-restrictions
%allow-injection
%requires uncontrolledprobe
%requires UncontrolledApiTrustCache

const Tenants = {
    "uncontrolled": PO_NO_UNCONTROLLED_APIS,
    "none": 0,
};

#! the tenant's code, which library code parses in the container that it created for it: it creates an object of the
#! probe's class, an uncontrolled API whose module enforces no restriction class, by its name at run time
const Src = "%requires uncontrolledprobe\nauto sub f() { object o = create_object(\"UncontrolledProbe::Probe\"); "
    "return o.value(); }";

string sub result(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

foreach hash<auto> t in (Tenants.pairIterator()) {
    foreach string how in (("private", "public")) {
        string name = t.key + "-" + how;
        Program tenant(PO_NEW_STYLE | t.value);
        tenant.parse(sprintf("%%new-style\n%%requires UncontrolledApiTrustCache\n"
            "code sub setup() { UncontrolledApiTrustCache::UncontrolledApiTrustCache::create(%y); "
            "return UncontrolledApiTrustCache::UncontrolledApiTrustCache::parseRef(%y, \"f\", %y); }\n"
            "auto sub tenant_call(code c) { return c(); }\n", name, name, Src), "tenant-" + name);
        code f = tenant.callFunction("setup");
        printf("%s|%s-before|%s\n", t.key, how, result(auto sub () {
            return tenant.callFunction("tenant_call", f);
        }));
        # the host applies the library module to the container that library code made for the tenant
        printf("%s|%s-apply|%s\n", t.key, how, result(auto sub () {
            UncontrolledApiTrustCache::UncontrolledApiTrustCache::apply(name, "UncontrolledApiTrustDecl",
                how == "private");
            return "applied";
        }));
        # the tenant's code that was parsed before the apply, called by the tenant and by the host
        printf("%s|%s-after-tenant|%s\n", t.key, how, result(auto sub () {
            return tenant.callFunction("tenant_call", f);
        }));
        printf("%s|%s-after-host|%s\n", t.key, how, result(auto sub () { return f(); }));
    }
}
