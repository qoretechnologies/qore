#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of CatalogSharedStateCallers.qtest: prints one line for each row
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

# library code if the test also has this directory in QORE_MODULE_DIR, else a module that the host loads by a path
%prepend-module-path "${SCRIPT_DIR}"
%requires DataProvider
%requires CatalogSharedStateModule

#! the inventory source of the host
const Source = "s-source";

#! how long code waits for another thread that needs the catalog
const Wait = 1500ms;

#! the code of the sandboxed Program
const CallerSource = '
%modern
%requires DataProvider
%requires CatalogSharedStateModule

string sub attempt(code c) {
    try {
        return "ok " + (c() ?? "");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

bool sub changed() {
    return True;
}

public string sub commit_direct() {
    return attempt(auto sub () { return DataProviderActionCatalog::commitDiscoveryCatalogMutation(\changed()); });
}

public string sub commit_by_name() {
    return attempt(auto sub () {
        return call_static_method("DataProviderActionCatalog", "commitDiscoveryCatalogMutation", \changed());
    });
}

public string sub commit_closure() {
    return attempt(auto sub () {
        return SharedState::relay(sub () {
            DataProviderActionCatalog::commitDiscoveryCatalogMutation(\changed());
        });
    });
}

public string sub commit_reference() {
    return attempt(auto sub () {
        return SharedState::relay(\DataProviderActionCatalog::commitDiscoveryCatalogMutation(), \changed());
    });
}

public string sub commit_thread() {
    Queue q();
    background sub () { q.push(commit_direct()); }();
    return q.get();
}

public string sub mark_direct(string source) {
    return attempt(auto sub () { DataProviderActionCatalog::markDiscoveryInventoryChanged(source); });
}

public string sub mark_by_name(string source) {
    return attempt(auto sub () {
        call_static_method("DataProviderActionCatalog", "markDiscoveryInventoryChanged", source);
    });
}

public string sub mark_closure(string source) {
    return attempt(auto sub () {
        SharedState::relay(sub () { DataProviderActionCatalog::markDiscoveryInventoryChanged(source); });
    });
}

public string sub mark_reference(string source) {
    return attempt(auto sub () {
        SharedState::relay(\DataProviderActionCatalog::markDiscoveryInventoryChanged(), source);
    });
}

public string sub module_change(bool c) {
    return attempt(auto sub () { return SharedState::change(c); });
}

public nothing sub module_change_stop(code stop) {
    SharedState::changeThen(stop);
}

public string sub module_change_closure() {
    return attempt(auto sub () { SharedState::changeInClosure(); });
}

public string sub module_mark(string source) {
    return attempt(auto sub () { SharedState::mark(source); });
}

public string sub load(string name) {
    return attempt(auto sub () { load_module(name); });
}

public string sub module_publish(string app) {
    return attempt(auto sub () { return SharedState::publish(app); });
}

# returns whether another thread could use the catalog while this code runs
auto sub meet(Queue started, Queue used, timeout wait) {
    started.push(True);
    try {
        used.get(wait);
        return "free";
    } catch (hash<ExceptionInfo> ex) {
        return "held";
    }
}

public code sub get_change(Queue started, Queue used, timeout wait) {
    return bool sub () { return meet(started, used, wait) == "free"; };
}

public code sub get_publisher(Queue started, Queue used, timeout wait) {
    return auto sub () { return meet(started, used, wait); };
}

DataProviderQualifiedDiscovery sub qualify(string app) {
    DataProviderDiscoverySession session = DataProviderActionCatalog::beginDiscovery((), (app,));
    DataProviderActionCatalog::collectDiscoveryExpectedInventory(session);
    return DataProviderActionCatalog::sealDiscovery(session, True);
}

public string sub own_publish(string app, Queue started, Queue used, timeout wait) {
    return attempt(auto sub () {
        return DataProviderActionCatalog::publishQualifiedDiscovery(qualify(app),
            get_publisher(started, used, wait));
    });
}

# a token is used once, whatever its publisher does
public string sub own_publish_twice(string app) {
    DataProviderQualifiedDiscovery qualification = qualify(app);
    code publish = auto sub () {
        return DataProviderActionCatalog::publishQualifiedDiscovery(qualification, auto sub () { return "once"; });
    };
    return attempt(publish) + " " + attempt(publish);
}

public auto sub listener_failures(*int id) {
    return DataProviderActionCatalog::getCatalogChangeListenerFailures(id);
}

public auto sub inventory_failures() {
    return DataProviderActionCatalog::getDiscoveryInventoryFailures();
}
';

#! Records the revisions that it is told of
class RecordingListener inherits DataProviderCatalogChangeListener {
    public {
        Queue revisions();
    }

    catalogChanged(int revision) {
        revisions.push(revision);
    }
}

class FailingListener inherits DataProviderCatalogChangeListener {
    catalogChanged(int revision) {
        throw "LISTENER-ERROR", "listener text", {"arg": "listener"};
    }
}

Program sub get_caller(string kind) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | (kind == "options" ? PO_NO_PROCESS_CONTROL : 0));
    p.parse(CallerSource, "caller");
    if (kind != "options") {
        SandboxManager sm();
        if (kind == "uncontrolled") {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    return p;
}

string sub attempt(code c) {
    try {
        return "ok " + (c() ?? "");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

sub row(string name, auto value) {
    printf("%s|%s\n", name, value.toString());
}

#! prints the result of the code and by how much the revision of the catalog advanced
sub counted(string name, code c) {
    int revision = DataProviderActionCatalog::getCatalogRevision();
    auto rv = c();
    row(name, sprintf("%s +%d", rv, DataProviderActionCatalog::getCatalogRevision() - revision));
}

#! runs code while another thread uses the catalog as soon as that code has started
string sub meet(code c, *code change) {
    Queue started();
    Queue used();
    Counter done(1);
    background sub () {
        on_exit done.dec();
        started.get();
        DataProviderActionCatalog::getCatalogRevision();
        if (change) {
            change();
        }
        used.push(True);
    }();
    on_exit done.waitForZero();
    return c(started, used);
}

DataProviderQualifiedDiscovery sub qualify(string app) {
    DataProviderDiscoverySession session = DataProviderActionCatalog::beginDiscovery((), (app,));
    DataProviderActionCatalog::collectDiscoveryExpectedInventory(session);
    return DataProviderActionCatalog::sealDiscovery(session, True);
}

#! returns the result of the code in a child made with fork()
string sub in_child(code c) {
    if (!Option::HAVE_FORK) {
        return "no fork";
    }
    Socket listener();
    listener.bind("127.0.0.1:0");
    listener.listen();
    int port = listener.getSocketInfo().port;
    stdout.sync();
    int pid = fork();
    if (!pid) {
        string result;
        try {
            result = c();
        } catch (hash<ExceptionInfo> ex) {
            result = ex.err + ": " + ex.desc;
        }
        Socket s();
        s.connect("127.0.0.1:" + port);
        s.send(result + "\n");
        s.close();
        exit(0);
    }
    # a child that does not report is ended
    bool reported;
    on_exit if (!reported) {
        kill(pid, SIGKILL);
    }
    *Socket child = listener.accept(60s);
    if (!child) {
        return "no answer";
    }
    reported = True;
    return trim(child.recv(-1, 60s));
}

string sub show(auto failures) {
    return (map sprintf("[%s: %s arg=%y ctx=%y]", $1.error, $1.description, $1.argument, $1.module_context),
        failures).join(" ");
}

string sub show_listener(auto failures) {
    return (map sprintf("[%s: %s arg=%y file=%y stack=%y]", $1.error.err, $1.error.desc, $1.error.arg,
        $1.error.file.val(), $1.error.callstack.val()), failures).join(" ");
}

sub main() {
    string kind = ARGV[0];
    Program p = get_caller(kind);
    bool fail = False;
    DataProviderActionCatalog::registerDiscoveryInventoryProvider(Source,
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> sub () {
            if (fail) {
                throw "SOURCE-ERROR", "source text", {"arg": "source"};
            }
            return new list<hash<DataProviderDiscoveryExpectedIdentityInfo>>();
        });

    # the caller's own code
    foreach string f in ("commit_direct", "commit_by_name", "commit_closure", "commit_reference", "commit_thread") {
        counted(f, string sub () { return p.callFunction(f); });
    }
    foreach string f in ("mark_direct", "mark_by_name", "mark_closure", "mark_reference") {
        counted(f, string sub () { return p.callFunction(f, Source); });
    }

    # the code of a module on the caller's thread
    counted("module_change", string sub () { return p.callFunction("module_change", True); });
    counted("module_no_change", string sub () { return p.callFunction("module_change", False); });
    if (*SandboxManager sm = p.getSandboxManager()) {
        # the caller is stopped after the registry has changed and before the catalog counts the change
        counted("module_change_stop", string sub () {
            on_exit sm.clearInterrupt();
            return attempt(auto sub () { p.callFunction("module_change_stop", sub () { sm.requestInterrupt(); }); });
        });
        # the catalog change listeners are told of such a change; no other section of the catalog runs meanwhile
        RecordingListener listener();
        int id = DataProviderActionCatalog::addCatalogChangeListener(listener);
        on_exit DataProviderActionCatalog::removeCatalogChangeListener(id);
        int revision = DataProviderActionCatalog::getCatalogRevision();
        string rv = attempt(auto sub () {
            p.callFunction("module_change_stop", sub () { sm.requestInterrupt(); });
        });
        sm.clearInterrupt();
        row("module_change_stop_told", sprintf("%s +%d", rv, listener.revisions.get(60s) - revision));
    }
    counted("module_change_closure", string sub () { return p.callFunction("module_change_closure"); });
    counted("module_mark", string sub () { return p.callFunction("module_mark", Source); });
    if (ARGV[1] == "library") {
        # the first load of a module on the caller's thread
        counted("load", string sub () { return p.callFunction("load", "CatalogFactoryLoad"); });
        row("load-factory", DataProvider::getFactory("m-factory") ? "present" : "absent");
        # DataProvider undoes the registrations of a module that it loads for the host
        counted("failed-load", string sub () {
            try {
                SharedState::load("CatalogFactoryFailedLoad");
                return "ok";
            } catch (hash<ExceptionInfo> ex) {
                return ex.err + ": " + ex.desc;
            }
        });
        row("failed-load-factory", DataProvider::getFactory("m-failed") ? "present" : "absent");
    }
    row("module_publish", p.callFunction("module_publish", "m-none"));

    # the lock of the catalog while a callback runs
    row("lock-caller-change", meet(string sub (Queue started, Queue used) {
        return DataProviderActionCatalog::commitDiscoveryCatalogMutation(
            p.callFunction("get_change", started, used, Wait)) ? "free" : "held";
    }));
    row("lock-caller-publisher", meet(string sub (Queue started, Queue used) {
        return attempt(auto sub () {
            return DataProviderActionCatalog::publishQualifiedDiscovery(qualify("m-none"),
                p.callFunction("get_publisher", started, used, Wait));
        });
    }));
    row("lock-own-publish", meet(string sub (Queue started, Queue used) {
        return p.callFunction("own_publish", "m-none", started, used, Wait);
    }));
    row("stale-own-publish", meet(string sub (Queue started, Queue used) {
        return p.callFunction("own_publish", "m-none", started, used, Wait);
    }, sub () { DataProviderActionCatalog::markDiscoveryInventoryChanged(Source); }));
    row("own_publish_twice", p.callFunction("own_publish_twice", "m-none"));
    code host = string sub (Queue started, Queue used) {
        started.push(True);
        try {
            used.get(100ms);
            return "free";
        } catch (hash<ExceptionInfo> ex) {
            return "held";
        }
    };
    row("lock-host-change", meet(string sub (Queue started, Queue used) {
        return DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
            return host(started, used) == "free";
        }) ? "free" : "held";
    }));
    row("lock-host-publisher", meet(string sub (Queue started, Queue used) {
        return DataProviderActionCatalog::publishQualifiedDiscovery(qualify("m-none"), auto sub () {
            return host(started, used);
        });
    }));

    # a change that the caller makes through a module, which runs without the lock: a host publishes meanwhile
    code publish = string sub (DataProviderQualifiedDiscovery qualification) {
        bool ran;
        string rv = attempt(auto sub () {
            return DataProviderActionCatalog::publishQualifiedDiscovery(qualification, auto sub () {
                ran = True;
                return "published";
            });
        });
        return rv + (ran ? " ran" : " not run");
    };
    foreach string end in ("changed", "error", "stop") {
        *SandboxManager sm = p.getSandboxManager();
        if (end == "stop" && !sm) {
            continue;
        }
        DataProviderQualifiedDiscovery qualification = qualify("m-none");
        Queue started();
        Queue go();
        Queue ended();
        background sub () {
            ended.push(attempt(auto sub () {
                p.callFunction("module_change_stop", sub () {
                    started.push(True);
                    go.get();
                    if (end == "error") {
                        throw "MUTATION-ERROR", "invented";
                    }
                    if (end == "stop") {
                        sm.requestInterrupt();
                    }
                });
            }));
        }();
        started.get();
        int revision = DataProviderActionCatalog::getCatalogRevision();
        string during = publish(qualification);
        # the revision has not advanced yet, so a discovery that is sealed now has the same one
        string sealed = publish(qualify("m-none"));
        string child = end == "changed" ? in_child(string sub () {
            # the thread that makes the change does not run here; the first call of the catalogue counts its change
            int first = DataProviderActionCatalog::getCatalogRevision() - revision;
            return sprintf("+%d +%d %s", first, DataProviderActionCatalog::getCatalogRevision() - revision,
                publish(qualify("m-none")));
        }) : "";
        during += sprintf(" / %s +%d", sealed, DataProviderActionCatalog::getCatalogRevision() - revision);
        go.push(True);
        string rv = ended.get();
        if (sm) {
            sm.clearInterrupt();
        }
        row("publish-during-" + end, during);
        row("publish-after-" + end, rv + " / " + publish(qualify("m-none")));
        if (end == "changed") {
            row("publish-in-child", child);
        }
    }
    # the thread that makes the change publishes nothing in it, and can publish after a nested change has ended
    counted("publish-own-change", string sub () {
        string rv;
        p.callFunction("module_change_stop", sub () {
            SharedState::change(False);
            rv = publish(qualify("m-none"));
        });
        return rv + " / " + publish(qualify("m-none"));
    });
    # a change of the host excludes a publication, which waits for it and is refused then
    {
        DataProviderQualifiedDiscovery qualification = qualify("m-none");
        Queue results();
        DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
            background sub () { results.push(publish(qualification)); }();
            return True;
        });
        row("publish-host-change", results.get());
    }

    # reading
    fail = True;
    row("inventory-host", show(DataProviderActionCatalog::getDiscoveryInventoryFailures()));
    row("inventory", show(p.callFunction("inventory_failures")));
    fail = False;
    FailingListener listener();
    int id = DataProviderActionCatalog::addCatalogChangeListener(listener);
    DataProviderActionCatalog::markDiscoveryInventoryChanged(Source);
    DataProviderActionCatalog::removeCatalogChangeListener(id);
    list<auto> failures = DataProviderActionCatalog::getCatalogChangeListenerFailures(id);
    row("listener-host", show_listener(failures));
    list<auto> read = p.callFunction("listener_failures", id);
    row("listener", show_listener(read));
    row("listener-all", p.callFunction("listener_failures").size());
    row("listener-rest", (failures[0]{"listener_id", "revision", "failed"}
        == read[0]{"listener_id", "revision", "failed"}) && read[0].fullType() == failures[0].fullType());
}

main();
