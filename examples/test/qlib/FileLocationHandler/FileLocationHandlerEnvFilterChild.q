#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by FileLocationHandlerEnvFilter.qtest with QORE_FILE_LOCATION_CONNECTIONS set: prints one "name=value" line
# per check, in the order given

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires FileLocationHandler

#! Prints the result of a check
sub report(string name, auto value) {
    printf("%s=%y\n", name, value);
}

#! Returns a Program with the given code, governed by a sandbox
Program sub get_governed(string src, string label, bool trusted) {
    Program pgm(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS, True);
    pgm.parse(src, label);
    SandboxManager sm();
    if (trusted) {
        sm.setUncontrolledApiPolicy(True);
    }
    pgm.setSandboxManager(sm);
    return pgm;
}

#! Returns whether a value records the sandbox of no caller, as code that a trusted sandbox governs sees it
bool sub has_no_sandbox_provenance(auto value) {
    Program checker = get_governed("bool sub clean(auto v) { "
        "return SandboxManager::isProcessWideRegistrationAllowedFor(v); }\n", "provenance-checker", True);
    return checker.callFunction("clean", value);
}

#! Reports how the host's own code sees the filter
sub report_host(string prefix) {
    report(prefix + "a", FileLocationHandler::connectionAllowed("conn-a", False));
    report(prefix + "a-write", FileLocationHandler::connectionAllowed("conn-a", True));
    report(prefix + "c", FileLocationHandler::connectionAllowed("conn-c", False));
    report(prefix + "space", FileLocationHandler::connectionAllowed(" ", False));
    *code<bool(string, bool)> filter = FileLocationHandler::getConnectionFilter();
    report(prefix + "getter", exists filter);
    if (filter) {
        report(prefix + "getter-a", filter("conn-a", False));
        report(prefix + "getter-c", filter("conn-c", False));
        report(prefix + "getter-clean", has_no_sandbox_provenance(filter));
    }
}

switch (ARGV[0]) {
    # code that a sandbox governs is the first caller: it initializes the filter from the environment
    case "sandboxed":
    case "trusted-governed": {
        Program tenant = get_governed("%requires FileLocationHandler\n"
            "bool sub allowed(string name) { return FileLocationHandler::connectionAllowed(name, False); }\n",
            "tenant-env-filter", ARGV[0] == "trusted-governed");
        report("tenant-a", tenant.callFunction("allowed", "conn-a"));
        report("tenant-c", tenant.callFunction("allowed", "conn-c"));
        report_host("host-");
        break;
    }

    # a filter set in code replaces the list of the environment
    case "replaced": {
        report_host("env-");
        FileLocationHandler::setConnectionFilter(bool sub (string name, bool write) { return !write; });
        report_host("set-");
        FileLocationHandler::setConnectionFilter();
        report_host("removed-");
        break;
    }

    default: {
        report_host("host-");
        break;
    }
}
