#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of CatalogFailureCallers.qtest: prints one line for each row
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

# library code if the test also has this directory in QORE_MODULE_DIR, else a module that the host loads by a path
%prepend-module-path "${SCRIPT_DIR}"
%requires DataProvider
%requires Mime
%requires CatalogFailureReporter

#! the code of the sandboxed Program
const ReaderSource = '
%modern
%requires DataProvider
%requires CatalogFailureReporter

string sub attempt(code c) {
    try {
        c();
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.err == "REPORTER-ERROR" ? ": " + ex.desc : "");
    }
}

hash<ExceptionInfo> sub invented() {
    try {
        throw "INVENTED", "invented text";
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
}

public string sub start_app(string app) {
    return attempt(sub () { FailureReporter::startApp(app); });
}

public string sub start_app_action(string app, string action) {
    return attempt(sub () { FailureReporter::startAppAndAction(app, action); });
}

public string sub start_thread(string app) {
    return attempt(sub () { FailureReporter::startInThread(app); });
}

public string sub start_kept(string app) {
    return attempt(sub () { FailureReporter::startKept(app); });
}

public string sub use_app(string app) {
    return attempt(sub () { DataProviderActionCatalog::getAppEx(app); });
}

public string sub own_direct(string app, *string action) {
    return attempt(sub () {
        DataProviderActionCatalog::reportInitializationFailure(action ? "action" : "app", app, action, invented());
    });
}

public string sub own_by_name(string app) {
    return attempt(sub () {
        call_static_method("DataProviderActionCatalog", "reportInitializationFailure", "app", app, NOTHING,
            invented());
    });
}

public string sub own_reference(string app) {
    return attempt(sub () {
        FailureReporter::relay(\DataProviderActionCatalog::reportInitializationFailure(), "app", app, NOTHING,
            invented());
    });
}

public string sub own_closure(string app) {
    return attempt(sub () {
        FailureReporter::relay(sub () {
            DataProviderActionCatalog::reportInitializationFailure("app", app, NOTHING, invented());
        });
    });
}

public string sub own_thread(string app) {
    Queue q();
    background sub () { q.push(own_direct(app)); }();
    return q.get();
}

public auto sub read(*list<string> apps) {
    return DataProviderActionCatalog::getInitializationFailures(apps);
}

public auto sub seal(list<string> apps) {
    DataProviderDiscoverySession session = DataProviderActionCatalog::beginDiscovery((), apps);
    DataProviderActionCatalog::collectDiscoveryExpectedInventory(session);
    try {
        return DataProviderActionCatalog::sealDiscovery(session, True).getReport().unavailable;
    } catch (hash<ExceptionInfo> ex) {
        return ex.arg.failures;
    }
}
';

Program sub reader(string kind) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | (kind == "options" ? PO_NO_PROCESS_CONTROL : 0));
    p.parse(ReaderSource, "reader");
    if (kind != "options") {
        SandboxManager sm();
        if (kind == "uncontrolled") {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    return p;
}

hash<DataProviderAppInfo> sub app_info(string name, bool external_io = False) {
    return <DataProviderAppInfo>{
        "name": name,
        "display_name": name,
        "short_desc": "failure caller test",
        "desc": "failure caller test",
        "groups": (AppGroup::DataTransformation,),
        "logo": "data",
        "logo_mime_type": MimeTypeSvg,
        "logo_file_name": "test.svg",
        "dynamic": True,
        "external_io": external_io,
    };
}

string sub show(auto failures) {
    return (map sprintf("[%s %s%s %s: %s arg=%y ctx=%y]", $1.kind, $1.app, $1.action ? "/" + $1.action : "",
        $1.error, $1.description, $1.argument, $1.module_context), failures).join(" ");
}

string sub stored(string app) {
    return show(DataProviderActionCatalog::getInitializationFailures((app,)));
}

sub row(string name, auto value) {
    printf("%s|%s\n", name, value.toString());
}

sub report_host(string kind, string app, *string action) {
    try {
        throw "HOST-ERROR", "host text of " + app, {"arg": "host"};
    } catch (hash<ExceptionInfo> ex) {
        DataProviderActionCatalog::reportInitializationFailure(kind, app, action, ex, "/invented/host");
    }
}

sub main() {
    string kind = ARGV[0];
    Program p = reader(kind);

    # true failures that a module reports on the thread of the caller
    row("true-app", p.callFunction("start_app", "t-app") + " " + stored("t-app"));
    row("true-action", p.callFunction("start_app_action", "t-act", "act") + " " + stored("t-act"));
    row("true-thread", p.callFunction("start_thread", "t-thread") + " " + stored("t-thread"));
    row("true-kept", p.callFunction("start_kept", "t-kept") + " " + stored("t-kept"));
    FailureReporter::registerPending(app_info("t-pend"), "act");
    row("true-deferred", p.callFunction("use_app", "t-pend") + " " + stored("t-pend"));
    report_host("app", "t-host");
    row("true-host", stored("t-host"));

    # the caller's own code
    report_host("app", "o-kept");
    int revision = DataProviderActionCatalog::getCatalogRevision();
    foreach string f in ("own_direct", "own_by_name", "own_reference", "own_closure", "own_thread") {
        row(f + "-new", p.callFunction(f, "o-" + f) + " " + stored("o-" + f));
        row(f + "-replace", p.callFunction(f, "o-kept") + " " + stored("o-kept"));
    }
    row("own-revision", DataProviderActionCatalog::getCatalogRevision() == revision);

    # reading
    DataProviderActionCatalog::registerApp(app_info("r-ok"));
    DataProviderActionCatalog::registerApp(app_info("r-ext", True));
    report_host("action", "r-ok", "act");
    report_host("action", "r-ext", "act");
    report_host("app", "r-none");
    list<string> apps = ("r-ok", "r-ext", "r-none");
    row("read-host", show(DataProviderActionCatalog::getInitializationFailures(apps)));
    row("read", show(p.callFunction("read", apps)));
    row("read-all", (map 1, p.callFunction("read"), $1.app =~ /^t-/ && $1.app != "t-pend").size());
    row("seal", show(p.callFunction("seal", apps)));
    DataProviderActionCatalog::registerDiscoveryInventoryProvider("r-source",
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> sub () {
            throw "SOURCE-ERROR", "source text", {"arg": "source"};
        });
    row("seal-source", show(p.callFunction("seal", apps)));
}

main();
