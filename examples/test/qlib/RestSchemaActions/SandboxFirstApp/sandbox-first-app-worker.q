#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of SandboxFirstAppTest: an application is registered once in a process, so each order of its first
# readers has a process of its own.  Prints the results as one line of JSON.

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires json
%requires DataProvider

%exec-class SandboxFirstAppWorker

class SandboxFirstAppWorker {
    private {
        #! reads or uses the request and response types of every action of a factory's provider, and tries to change a
        #! schema
        const ReaderSource = "%requires DataProvider

hash<string, int> sub read_types(string factory, hash<auto> opts) {
    hash<string, int> rv = {'request': 0, 'response': 0};
    walk(DataProvider::getFactoryEx(factory).create(opts), \\rv);
    return rv;
}

sub walk(AbstractDataProvider provider, reference<hash<string, int>> rv) {
    if (provider.getInfo().supports_request) {
        if (provider.getRequestType()) {
            ++rv.request;
        }
        if (provider.getResponseType()) {
            ++rv.response;
        }
    }
    foreach string name in (provider.getChildProviderNames() ?? ()) {
        walk(provider.getChildProviderEx(name), \\rv);
    }
}

# uses each type once, and returns the number of uses by their outcome
hash<string, int> sub use_types(string factory, hash<auto> opts) {
    hash<string, int> rv = {};
    walk_use(DataProvider::getFactoryEx(factory).create(opts), \\rv);
    return rv;
}

sub walk_use(AbstractDataProvider provider, reference<hash<string, int>> rv) {
    if (provider.getInfo().supports_request) {
        foreach code get_type in (\\provider.getRequestType(), \\provider.getResponseType()) {
            string outcome;
            try {
                *AbstractDataProviderType type = get_type();
                if (!type) {
                    continue;
                }
                outcome = use_type(type);
            } catch (hash<ExceptionInfo> ex) {
                outcome = ex.err;
            }
            rv{outcome} = (rv{outcome} ?? 0) + 1;
        }
    }
    foreach string name in (provider.getChildProviderNames() ?? ()) {
        walk_use(provider.getChildProviderEx(name), \\rv);
    }
}

string sub use_type(AbstractDataProviderType type) {
    try {
        type.getName();
        type.getFields();
        type.acceptsValue({});
        return 'accepted';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a type that belongs to the calling program only
AbstractDataProviderType sub make_type() {
    HashDataType rv('own');
    rv.addField(new QoreDataField('name', 'name', AbstractDataProviderTypeMap.'*string'));
    return rv;
}

auto sub run(code c) {
    return c();
}

string sub attempt(code call) {
    try {
        call();
        return 'changed';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

hash<string, string> sub change(object schema, string ref) {
    object type = schema.getTypeForReference(ref);
    return {
        'replace': attempt(sub () { schema.replaceTypeForReference(ref, AbstractDataProviderTypeMap.string); }),
        'base-path': attempt(sub () { schema.setBasePath('/changed'); }),
        'field': attempt(sub () {
            type.addField(new QoreDataField('added', 'added', AbstractDataProviderTypeMap.string));
        }),
    };
}
";

        #! the modules with one action set instead of a list or hash of them
        const SingleActionSet = {"ExaDataProvider": True};

        string module_name;
        string app;
        string factory;
        hash<auto> opts;
    }

    constructor() {
        *string order;
        (module_name, app, factory, *string opt_json, order) = ARGV;
        opts = parse_json(opt_json);
        load_module(module_name);
        if (order == "interrupted-first") {
            printf("%s\n", make_json(interruptFirstReader()));
            return;
        }
        hash<auto> rv;
        switch (order) {
            case "restricted-first":
                rv.types = readTypes(makeProgram(False, "tenant"));
                break;
            case "trusted-first":
                rv.types = readTypes(makeProgram(True));
                break;
            case "two-first":
                rv.types = readConcurrently();
                break;
            case "host-first":
                # before anything uses, and so registers, the application
                rv.published = SandboxManager::isRegisteredObject(getSchema());
                rv.actions_first = getActions();
                rv.types = readTypes(makeProgram(False, "tenant"));
                break;
            case =~ /^limit-[0-9]+$/:
                rv.stopped = stopByLimit(order.substr("limit-".size()).toInt());
                rv.next = readNext(order =~ /5/);
                break;
            case "stop-limit":
            case "stop-interrupt":
            case "stop-cancel":
                rv.stopped = stopBuild(order.substr("stop-".size()));
                rv.next = readNext(order == "stop-interrupt");
                break;
            default:
                throw "WORKER-ERROR", sprintf("unknown order %y", order);
        }
        rv.actions = getActions();
        rv.failures = (map $1.error + ": " + $1.description, DataProviderActionCatalog::getInitializationFailures(),
            $1.app == app) ?? ();
        rv.change = tryChanges();
        printf("%s\n", make_json(rv));
    }

    private int getActions() {
        return DataProviderActionCatalog::getActionsEx(app).size();
    }

    private hash<auto> readTypes(Program p) {
        return p.callFunction("read_types", factory, opts);
    }

    #! A sandbox reads the types first and is then interrupted; the interrupt is never cleared
    /** Each step uses all types of the application in another sandbox and in the host: while the first sandbox is
        interrupted, and after its %Program has been deleted.
    */
    private hash<auto> interruptFirstReader() {
        SandboxManager first = makeManager(False, "tenant");
        *Program p = makeProgramFor(first);
        hash<auto> rv;
        rv.types = readTypes(p);
        # a type that belongs to the first sandbox shows that the interrupt is in effect for what is its own
        AbstractDataProviderType own = p.callFunction("make_type");
        Program second = makeProgram(False, "tenant-2");
        Program host(PO_MODERN);
        host.parse(ReaderSource, "type-reader");
        rv.own_before = host.callFunction("use_type", own);

        first.requestInterrupt();
        # the other sandbox goes first, so that it does not find types that the host has built
        rv.second_interrupted = second.callFunction("use_types", factory, opts);
        rv.host_interrupted = host.callFunction("use_types", factory, opts);
        rv.own_interrupted = host.callFunction("use_type", own);

        delete p;
        rv.second_deleted = second.callFunction("use_types", factory, opts);
        rv.host_deleted = host.callFunction("use_types", factory, opts);
        rv.interrupt_requested = first.isInterruptRequested();

        rv.actions = getActions();
        # the output types that the registered actions give to every caller
        hash<string, int> outputs = {};
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActionsEx(app)) {
            if (action.output_type) {
                string outcome = host.callFunction("use_type", action.output_type);
                outputs{outcome} = (outputs{outcome} ?? 0) + 1;
            }
        }
        rv.outputs = outputs;
        return rv;
    }

    #! Reads the types in a sandbox with the given time limit; returns the error that ended the read, if any
    private *string stopByLimit(int ms) {
        SandboxManager sm = makeManager(False, "tenant");
        sm.setWallTimeLimit(ms);
        try {
            readTypes(makeProgramFor(sm));
        } catch (hash<ExceptionInfo> ex) {
            # a limit that passes while the choices of an overlay are checked is reported as an error of that check,
            # which names the limit (RestSchemaActionOperation::checkOverlayChoices()); an error with another cause is
            # returned as it is
            return ex.err == "REST-SCHEMA-ACTION-ERROR" && ex.desc =~ /\(SANDBOX-TIMEOUT: /
                ? "SANDBOX-TIMEOUT"
                : ex.err;
        }
    }

    #! Stops sandboxed code that builds the types of the schema of the application
    /** Each type of the first half of the schemas has a build of its own, which ends; the others have one build, which
        is stopped when it has built them all.

        @return the error that ended the build
    */
    private string stopBuild(string how) {
        object schema = getSchema();
        SandboxManager sm = makeManager(False, "tenant");
        int tid = gettid();
        list<string> names = keys schema.components.schemas;
        int half = names.size() / 2;
        code build = sub () {
            map schema.getTypeForReference($1), names[..half - 1];
            schema.runTypeBuild(sub () {
                foreach string name in (names[half..]) {
                    schema.getTypeForReference(name);
                    schema.getTypeForReference(name, False);
                }
                switch (how) {
                    # set when the types have been built, so that it cannot pass before
                    case "limit": sm.setWallTimeLimit(1); break;
                    case "interrupt": background sm.requestInterrupt(); break;
                    case "cancel": background cancel_thread(tid, "test"); break;
                }
                Counter never(1);
                never.waitForZero();
            });
        };
        try {
            makeProgramFor(sm).callFunction("run", build);
        } catch (hash<ExceptionInfo> ex) {
            clear_thread_cancel();
            return ex.err;
        }
        throw "WORKER-ERROR", "the build was not stopped";
    }

    #! What the host and code in another sandbox get after a stop, each on this thread and on another one
    private list<hash<auto>> readNext(bool sandbox_first) {
        list<hash<auto>> rv = ();
        foreach string reader in (sandbox_first ? ("sandbox", "host") : ("host", "sandbox")) {
            foreach bool same_thread in (sandbox_first, !sandbox_first) {
                Queue result();
                code read = sub () {
                    try {
                        result.push(reader == "host" ? getActions() : readTypes(makeProgram(False, "tenant-2")));
                    } catch (hash<ExceptionInfo> ex) {
                        result.push(ex.err + ": " + ex.desc);
                    }
                };
                if (same_thread) {
                    read();
                } else {
                    background read();
                }
                push rv, {"reader": reader, "same_thread": same_thread, "result": result.get()};
            }
        }
        return rv;
    }

    #! Two sandboxes of different isolation domains start to read the types at the same time
    private hash<auto> readConcurrently() {
        Counter ready(2);
        Counter start(1);
        Queue results();
        foreach string domain in ("tenant-1", "tenant-2") {
            Program p = makeProgram(False, domain);
            background sub () {
                ready.dec();
                start.waitForZero();
                try {
                    results.push(readTypes(p));
                } catch (hash<ExceptionInfo> ex) {
                    results.push({"error": ex.err + ": " + ex.desc});
                }
            }();
        }
        ready.waitForZero();
        start.dec();
        hash<auto> first = results.get();
        hash<auto> second = results.get();
        if (first != second) {
            throw "WORKER-ERROR", sprintf("different results: %y and %y", first, second);
        }
        return first;
    }

    #! What sandboxed code can do with the schema of an action set of the application, and whether it had an effect
    private hash<auto> tryChanges() {
        object schema = getSchema();
        string ref = getReference(schema);
        hash<auto> rv;
        foreach hash<auto> i in ({"restricted": makeProgram(False, "tenant-3"), "trusted": makeProgram(True)}
                .pairIterator()) {
            object before = schema.getTypeForReference(ref);
            string base_path = schema.getBasePath();
            int fields = before.getFields().size();
            hash<auto> results = i.value.callFunction("change", schema, ref);
            rv{i.key} = {
                "results": results,
                "unchanged": before === schema.getTypeForReference(ref) && base_path == schema.getBasePath()
                    && fields == before.getFields().size(),
            };
        }
        return rv;
    }

    #! Returns the schema of the first action set of the application
    private object getSchema() {
        string cls = module_name.substr(0, module_name.size() - "DataProvider".size()) + "Schema";
        if (SingleActionSet{module_name}) {
            return call_static_method(cls, "getActionSet").getSchema();
        }
        auto sets = call_static_method(cls, "getActionSets");
        return (sets.typeCode() == NT_HASH ? sets.firstValue() : sets[0]).getSchema();
    }

    #! Returns the name of the first schema of the description that has fields
    private string getReference(object schema) {
        foreach string name in (keys schema.components.schemas) {
            if (schema.getTypeForReference(name).getFields()) {
                return name;
            }
        }
        throw "WORKER-ERROR", "no schema with fields";
    }

    private static Program makeProgram(bool trusted, *string domain) {
        return makeProgramFor(makeManager(trusted, domain));
    }

    private static SandboxManager makeManager(bool trusted, *string domain) {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(False);
        if (trusted) {
            sm.setUncontrolledApiPolicy(True);
        } else {
            sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
            sm.setIsolationDomain(domain);
        }
        return sm;
    }

    private static Program makeProgramFor(SandboxManager sm) {
        Program p(PO_MODERN | PO_NO_EXTERNAL_INFO);
        p.setSandboxManager(sm);
        p.parse(ReaderSource, "type-reader");
        return p;
    }
}
