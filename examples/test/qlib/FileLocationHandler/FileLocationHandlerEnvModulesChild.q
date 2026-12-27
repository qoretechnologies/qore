#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by FileLocationHandlerEnvModules.qtest with QORE_FILE_LOCATION_HANDLERS set: the argument names the first code
# that needs a handler; prints one "name=value" line per check

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires FileLocationHandler

#! The results of the calls near the end of the stack: "known", "unknown" or the code of an error -> how often
our hash<string, int> answers = {};

#! Reports if the scheme of the test module is known
string sub ask() {
    try {
        return FileLocationHandler::isSchemeSupported("envtest") ? "known" : "unknown";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! Asks from the end of the stack upwards until an answer is not an error
bool sub ask_deep() {
    bool done;
    try {
        done = ask_deep();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "STACK-LIMIT-EXCEEDED") {
            rethrow;
        }
        done = False;
    }
    if (!done) {
        try {
            string answer = ask();
            answers{answer} = (answers{answer} ?? 0) + 1;
            done = answer == "known" || answer == "unknown";
        } catch (hash<ExceptionInfo> ex) {
            # too little stack for the call itself
        }
    }
    return done;
}

#! The parse options of the callers that are restricted without a sandbox
const OptionKinds = {
    "option-info": PO_NO_EXTERNAL_INFO,
    "option-databases": PO_NO_DATABASE,
    "option-files": PO_NO_FILESYSTEM,
    "option-modules": PO_NO_MODULES,
    "option-threads": PO_NO_THREAD_CONTROL,
};

#! Asks from code that a sandbox governs, or that is restricted by a parse option only
string sub ask_governed(string kind) {
    Program p(PO_NEW_STYLE);
    p.loadModule("FileLocationHandler");
    p.parse("string sub ask() { return FileLocationHandler::isSchemeSupported('envtest') ? 'known' : 'unknown'; }",
        "governed");
    if (*int option = OptionKinds{kind}) {
        p.setParseOptions(option);
        return p.callFunction("ask");
    }
    if (kind == "no-modules") {
        p.setParseOptions(PO_NO_MODULES);
    }
    SandboxManager sm();
    sm.setEnforcementLevel(QSEL_TENANT_ISOLATION | QSEL_CODE_SAFETY);
    if (kind == "no-files") {
        sm.setFilesystemDefaultPolicy(False);
    } else if (kind == "time") {
        # the initialization of the module waits for a second
        sm.setWallTimeLimit(300);
    }
    p.setSandboxManager(sm);
    try {
        return p.callFunction("ask");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

{
    string kind = shift ARGV;
    switch (kind) {
        case "host":
            printf("first=%s\n", ask());
            break;
        case "no-thread":
            # the first load of the module fails as if there were no thread for it
            setenv("ENV_HANDLER_NO_THREAD", "1");
            printf("first=%s\n", ask());
            break;
        case "cycle-direct":
            load_module(getenv("QORE_FILE_LOCATION_HANDLERS"));
            # fall through
        case "cycle":
            printf("first=%s\n", FileLocationHandler::isSchemeSupported("envcycle") ? "known" : "unknown");
            printf("lookup=%s\n", getenv("ENV_CYCLE_LOOKUP") ?? "none");
            break;
        case "stack":
            ask_deep();
            # the first answers must be errors, or the module was not needed with too little stack
            printf("errors=%s\n", (select keys answers, $1 =~ /STACK-LIMIT-EXCEEDED/) ? "yes" : "no");
            break;
        default:
            printf("first=%s\n", ask_governed(kind));
            break;
    }
    printf("later=%s\n", ask());
    if (ask() == "known") {
        printf("second=%s\n", FileLocationHandler::getTextFileFromLocation("envtest://second"));
        printf("loads=%s\n", FileLocationHandler::getTextFileFromLocation("envtest://loads"));
    }
}
