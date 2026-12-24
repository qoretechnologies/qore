%modern
%no-child-restrictions
# Copyright (C) 2026 Qore Technologies, s.r.o.

hash<ExceptionInfo> sub attempt(string kind) {
    try {
        switch (kind) {
            case "nested":
                load_module_masked("DetailParent", 0, PO_NO_NETWORK);
                break;
            case "masked":
                load_module_masked("InitDetail", 0, PO_NO_NETWORK);
                break;
            case "restricted":
            case "other": {
                Program p(PO_NEW_STYLE | (kind == "restricted" ? PO_NO_EXTERNAL_INFO : 0));
                p.loadModule("InitDetail");
                break;
            }
            case "native":
                load_module("aotv1fail");
                break;
            default:
                load_module("InitDetail");
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
    throw "TEST-ERROR", "module unexpectedly loaded";
}

sub checkRetry(hash<ExceptionInfo> ex, bool detail) {
    if (ex.err != "LOAD-MODULE-ERROR" || ex.arg != "InitDetail" || ex.desc !~ /failed on a prior attempt/) {
        throw "TEST-ERROR", "wrong retry error: " + ex.desc;
    }
    if (detail ? (ex.desc !~ /INIT-ROOT/ || ex.desc !~ /fixture failed/)
            : ex.desc =~ /INIT-ROOT|fixture failed/) {
        throw "TEST-ERROR", "wrong retry detail: " + ex.desc;
    }
}

string kind = ARGV[0];
if (kind == "native") {
    for (int i = 0; i < 2; ++i) {
        hash<ExceptionInfo> ex = attempt(kind);
        if (ex.err != "INIT-ERROR" || ex.desc !~ /init fails/) {
            throw "TEST-ERROR", "native init was not retried";
        }
    }
} else if (kind == "threads") {
    Counter ready(2);
    Queue result();
    background sub () {
        ready.dec();
        ready.waitForZero();
        result.push(attempt("plain"));
    }();
    ready.dec();
    ready.waitForZero();
    hash<ExceptionInfo> first = attempt("plain");
    hash<ExceptionInfo> second = result.get(30000);
    # A waiter can receive the original error from the in-progress load, or see the registered failure.
    if (first.err != "INIT-ROOT" && second.err != "INIT-ROOT") {
        throw "TEST-ERROR", "neither thread reported the init exception";
    }
    foreach hash<ExceptionInfo> ex in (first, second) {
        if (ex.err == "LOAD-MODULE-ERROR") {
            checkRetry(ex, True);
        } else if (ex.err != "INIT-ROOT" || ex.desc !~ /fixture failed/) {
            throw "TEST-ERROR", "wrong thread result: " + ex.desc;
        }
    }
    checkRetry(attempt("plain"), True);
} else {
    hash<ExceptionInfo> first = attempt(kind);
    if (first.err != "INIT-ROOT") {
        throw "TEST-ERROR", first.desc;
    }
    if (kind == "long") {
        hash<ExceptionInfo> ex = attempt("plain");
        if (ex.err != "LOAD-MODULE-ERROR" || ex.desc !~ /INIT-ROOT.*detail-ž+\.\.\.$/ || ex.desc.size() > 1024) {
            throw "TEST-ERROR", "retry detail was not bounded";
        }
    } else {
        checkRetry(attempt("plain"), kind == "plain");
        checkRetry(attempt("other"), kind == "plain");
        checkRetry(attempt("masked"), False);
        checkRetry(attempt("restricted"), False);
    }
}
printf("OK\n");
