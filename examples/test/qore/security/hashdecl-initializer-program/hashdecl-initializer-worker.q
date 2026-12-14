#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of hashdecl-initializer-program.qtest: the member initializers of a hashdecl, and the default values that
# the reflection API evaluates, are the code of the module that declares them, whatever the code that creates the hash
# or reads the value: a sandboxed caller restricted from external information, and an unrestricted one, call the code
# of a module that declares the domain and create the modules' hashes themselves; prints one "<kind>/<case>=ok" line
# per check, or the expected and the actual result

%modern
%no-child-restrictions
%requires HdUndeclared
%requires HdDeclared

#! the code of the calling Programs: each case returns "host" for the name of the host, or the error
const CallerSource = "%requires HdUndeclared
%requires HdDeclared
our string q_host;
string sub res(code c) {
    try {
        auto v = c();
        return v === q_host ? \"host\" : v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
hash<string, string> sub run() {
    return {
        # the code of the module that declares the domain creates the other module's hashes and reads the default
        # values of its members: their initializers are that module's code
        \"decl-undeclared-hash\": res(\\HdDeclared::undeclaredHash()),
        \"decl-undeclared-cast\": res(\\HdDeclared::undeclaredCast()),
        \"decl-undeclared-child\": res(\\HdDeclared::undeclaredChild()),
        # from a hash that sets only some of the members: the initializers of the others still run
        \"decl-undeclared-hash-partial\": res(\\HdDeclared::undeclaredHashPartial()),
        \"decl-undeclared-cast-partial\": res(\\HdDeclared::undeclaredCastPartial()),
        \"decl-undeclared-literal-partial\": res(\\HdDeclared::undeclaredLiteralPartial()),
        \"decl-undeclared-hash-partial-value\": res(string sub () {
            return HdDeclared::undeclaredHashPartialValue(\"given\");
        }),
        \"decl-undeclared-cast-temporary-partial\": res(\\HdDeclared::undeclaredCastTemporaryPartial()),
        # from a hash that sets the member whose initializer is code: the value given, no initializer runs
        \"decl-undeclared-cast-set\": res(\\HdDeclared::undeclaredCastSet()),
        \"decl-undeclared-class-default\": res(\\HdDeclared::undeclaredClassDefault()),
        \"decl-undeclared-hash-default\": res(\\HdDeclared::undeclaredHashDefault()),
        # and its own: their initializers are its own code
        \"decl-own-hash\": res(\\HdDeclared::ownHash()),
        \"decl-own-class-default\": res(\\HdDeclared::ownClassDefault()),
        \"decl-own-hash-default\": res(\\HdDeclared::ownHashDefault()),
        # a static variable whose initializer its first read runs: it runs as the module's initialization, as when
        # the class is committed, whatever code reads the variable first
        \"decl-undeclared-deferred-static\": res(\\HdDeclared::undeclaredDeferredStatic()),
        # the caller creates the modules' hashes and objects itself
        \"caller-declared-hash\": res(string sub () { hash<HdDeclared::HostInfo> h(); return h.host; }),
        \"caller-declared-cast\": res(string sub () { return cast<hash<HdDeclared::HostInfo>>({}).host; }),
        \"caller-declared-object\": res(string sub () { HdDeclared::Holder o(); return o.host; }),
        \"caller-declared-value-child\": res(string sub () { hash<HdDeclared::ValueChild> h(); return h.host; }),
        \"caller-declared-undeclared-child\": res(string sub () {
            hash<HdDeclared::UndeclaredChild> h();
            return h.host;
        }),
        \"caller-undeclared-hash\": res(string sub () { hash<HdUndeclared::HostInfo> h(); return h.host; }),
        \"caller-declared-hash-partial\": res(string sub () {
            hash<HdDeclared::PartInfo> h({\"kind\": \"given\"});
            return h.host;
        }),
        \"caller-declared-cast-partial\": res(string sub () {
            return cast<hash<HdDeclared::PartInfo>>({\"kind\": \"given\"}).host;
        }),
        \"caller-declared-hash-partial-value\": res(string sub () {
            string kind = \"given\";
            hash<HdDeclared::PartInfo> h({\"kind\": kind});
            return h.host;
        }),
        \"caller-undeclared-hash-partial-value\": res(string sub () {
            string kind = \"given\";
            hash<HdUndeclared::PartInfo> h({\"kind\": kind});
            return h.host;
        }),
        \"caller-declared-literal-partial\": res(string sub () {
            return (<HdDeclared::PartInfo>{\"kind\": \"given\"}).host;
        }),
        \"caller-undeclared-cast-partial\": res(string sub () {
            return cast<hash<HdUndeclared::PartInfo>>({\"kind\": \"given\"}).host;
        }),
        \"caller-undeclared-object\": res(string sub () { HdUndeclared::Holder o(); return o.host; }),
        \"caller-declared-deferred-static\": res(string sub () { return HdDeclared::DeferredStatic::host; }),
        \"caller-undeclared-deferred-static\": res(string sub () { return HdUndeclared::DeferredByCaller::host; }),
    };
}
";

#! the results that the code of a sandboxed Program restricted from external information gets
const Refused = "INVALID-FUNCTION-ACCESS";
const SandboxedExpected = {
    "decl-undeclared-hash": Refused,
    "decl-undeclared-cast": Refused,
    "decl-undeclared-child": Refused,
    "decl-undeclared-hash-partial": Refused,
    "decl-undeclared-cast-partial": Refused,
    "decl-undeclared-literal-partial": Refused,
    "decl-undeclared-hash-partial-value": Refused,
    "decl-undeclared-cast-temporary-partial": Refused,
    "decl-undeclared-cast-set": "string",
    "decl-undeclared-class-default": Refused,
    "decl-undeclared-hash-default": Refused,
    "decl-own-hash": "host",
    "decl-own-class-default": "host",
    "decl-own-hash-default": "host",
    # the initializer of a static variable runs as when the class is committed, whichever code reads it first
    "decl-undeclared-deferred-static": "host",
    "caller-declared-hash": "host",
    "caller-declared-cast": "host",
    "caller-declared-object": "host",
    "caller-declared-value-child": "host",
    "caller-declared-undeclared-child": Refused,
    "caller-undeclared-hash": Refused,
    "caller-declared-hash-partial": "host",
    "caller-declared-cast-partial": "host",
    "caller-declared-literal-partial": "host",
    "caller-declared-hash-partial-value": "host",
    "caller-undeclared-hash-partial-value": Refused,
    "caller-undeclared-cast-partial": Refused,
    "caller-undeclared-object": Refused,
    "caller-declared-deferred-static": "host",
    "caller-undeclared-deferred-static": "host",
};

#! the kinds of calling Programs
const Kinds = {
    # restricted from external information, with a sandbox that allows the file system and the network
    "sandboxed": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": True, "expected": SandboxedExpected},
    "unrestricted": {"po": 0, "sandboxed": False, "expected": map {$1: SandboxedExpected{$1} == "string" ? "string"
        : "host"}, keys SandboxedExpected},
};

list<string> results = ();

sub check(string key, auto expected, auto actual) {
    results += expected === actual
        ? key + "=ok"
        : sprintf("%s=expected %y, got %y", key, expected, actual);
}

Program sub make_program(hash<auto> kind) {
    Program p(PO_MODERN | kind.po);
    if (kind.sandboxed) {
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(CallerSource, "hashdecl-initializer-caller");
    p.setGlobalVarValue("q_host", gethostname());
    return p;
}

foreach hash<auto> kind in (Kinds.pairIterator()) {
    Program p = make_program(kind.value);
    hash<auto> r = p.callFunction("run");
    foreach string k in (keys kind.value.expected) {
        check(kind.key + "/" + k, kind.value.expected{k}, r{k});
    }
    check(kind.key + "/cases", kind.value.expected.size(), r.size());
}

map printf("%s\n", $1), results;
