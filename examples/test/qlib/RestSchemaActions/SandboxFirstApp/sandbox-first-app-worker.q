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
        #! reads the request and response types of every action of a factory's provider, and tries to change a schema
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
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(False);
        if (trusted) {
            sm.setUncontrolledApiPolicy(True);
        } else {
            sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
            sm.setIsolationDomain(domain);
        }
        Program p(PO_MODERN | PO_NO_EXTERNAL_INFO);
        p.setSandboxManager(sm);
        p.parse(ReaderSource, "type-reader");
        return p;
    }
}
