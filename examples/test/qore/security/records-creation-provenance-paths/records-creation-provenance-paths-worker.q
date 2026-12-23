#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# the worker of records-creation-provenance-paths.qtest: for every path, prints the negated answer of
# SandboxManager::recordsCreationProvenance() on it (q) and whether trusted code can publish the objects (of a class
# of a module and of a builtin class) created on the same path (SandboxManager::checkPublication()), as JSON
#
# ARGV[0]: the path of RecordsProvenancePath.qm (not library code); the "lib" directory next to this file must be
# first in the module path, so that RecordsProvenanceProbe is library code

%modern
%requires DataProvider
%requires json

# host code: the query and the objects, created on the same path
hash<auto> sub host_probe() {
    return {"q": !SandboxManager::recordsCreationProvenance(),
        "value": (new DataProvider::HashDataType("records-provenance-probe"), new StringOutputStream())};
}
hash<auto> sub host_policy_probe() {
    return SandboxManager::callWithSystemPolicy(\host_probe());
}
hash<auto> sub host_bg_probe() {
    Queue q();
    background q.push(host_probe());
    return q.get(60s);
}

# the Program whose sandbox composed_probe() composes with the one of its caller
our *Program composed_with;
hash<auto> sub composed_probe() {
    return SandboxManager::callGovernedComposed(\host_probe(), composed_with);
}

# the code of a reader: its own code, the host's functions that it imported, the objects that the host lends it and
# the code that it gives the host
const ReaderSource = "%requires DataProvider
hash<auto> sub direct() {
    return {'q': !SandboxManager::recordsCreationProvenance(),
        'value': (new DataProvider::HashDataType('records-provenance-probe'), new StringOutputStream())};
}
hash<auto> sub via_import() { return host_probe(); }
hash<auto> sub via_composed() { return composed_probe(); }
hash<auto> sub via_policy() { return host_policy_probe(); }
hash<auto> sub via_host_bg() { return host_bg_probe(); }
hash<auto> sub via_host_closure(code c) { return c(); }
hash<auto> sub via_lent(object o) { return o.lentProbe(); }
hash<auto> sub via_own_bg() {
    Queue q();
    background q.push(host_probe());
    return q.get(60s);
}
hash<auto> sub via_detached() { return SandboxManager::callDetached(\\host_probe()); }
hash<auto> sub via_lent_detached(object o) {
    return SandboxManager::callDetached(hash<auto> sub () { return o.lentProbe(); });
}
class R {
    hash<auto> m() { return host_probe(); }
}
hash<auto> sub own_class() {
    return {'q': !SandboxManager::recordsCreationProvenance(), 'value': (new R(), new StringOutputStream())};
}
code sub own_closure() { return hash<auto> sub () { return host_probe(); }; }
code sub own_call_ref() { return \\host_probe(); }
object sub own_object() { return new R(); }
object sub own_tree_map() { return new TreeMap(); }
Queue sub own_queue() { Queue q(); q.push(own_closure()); return q; }
";

Program sub reader(int po, *SandboxManager sm) {
    Program p(PO_NEW_STYLE | po);
    foreach string f in (("host_probe", "host_policy_probe", "host_bg_probe", "composed_probe")) {
        p.importFunction(f);
    }
    if (sm) {
        p.setSandboxManager(sm);
    }
    p.parse(ReaderSource, "reader");
    return p;
}

SandboxManager sub manager(bool trusted) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    if (trusted) {
        sm.setUncontrolledApiPolicy(True);
    }
    return sm;
}

hash<string, hash<auto>> results;

# the ground truth: trusted code (this code, which no sandbox governs and which has no restrictions) can publish it
bool sub publishable(auto v) {
    try {
        SandboxManager::checkPublication(v);
        return True;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
            rethrow;
        }
        return False;
    }
}
# the first object of a probe is of a class that Qore code declared (a module's, or the reader's own), the second of a
# builtin class
sub add(string path, hash<auto> h) {
    results{path} = {"q": h.q, "publishable": publishable(h.value),
        "declared_class": publishable(h.value[0]), "builtin_class": publishable(h.value[1])};
}

# a library module's initialization that restricted code triggers
{
    Program p(PO_NEW_STYLE | PO_NO_TERMINAL_IO);
    p.parse("string sub load_it(string mod) { try { load_module(mod); return 'loaded'; } "
        "catch (hash<ExceptionInfo> ex) { return ex.err + ': ' + ex.desc; } }", "load");
    string r = p.callFunction("load_it", "RecordsProvenanceProbe");
    if (r != "loaded") {
        throw "LOAD-ERROR", r;
    }
}
load_module("RecordsProvenanceProbe");
add("library_init", call_static_method("RecordsProvenanceProbe::Probe", "take", "library_init"));

add("host", host_probe());
add("host_bg", host_bg_probe());
object lender = create_object("RecordsProvenanceProbe::Probe");
add("host_lent", lender.lentProbe());

foreach hash<auto> i in ({"sandboxed": False, "trusted_sandbox": True}.pairIterator()) {
    Program p = reader(0, manager(i.value));
    add(i.key + " direct", p.callFunction("direct"));
    add(i.key + " via_import", p.callFunction("via_import"));
    add(i.key + " via_lent", p.callFunction("via_lent", lender));
    add(i.key + " host_calls_closure", p.callFunction("own_closure")());
    add(i.key + " host_calls_method", p.callFunction("own_object").m());
    if (i.value) {
        add(i.key + " via_detached", p.callFunction("via_detached"));
        add(i.key + " via_lent_detached", p.callFunction("via_lent_detached", lender));
    }
}

hash<string, int> options = {
    "PO_NO_TERMINAL_IO": PO_NO_TERMINAL_IO,
    "PO_NO_NETWORK": PO_NO_NETWORK,
    "PO_NO_FILESYSTEM": PO_NO_FILESYSTEM,
    "PO_NO_EXTERNAL_INFO": PO_NO_EXTERNAL_INFO,
    "PO_NO_PROCESS_CONTROL": PO_NO_PROCESS_CONTROL,
    "PO_NO_UNCONTROLLED_APIS": PO_NO_UNCONTROLLED_APIS,
    "PO_NO_GLOBAL_VARS": PO_NO_GLOBAL_VARS,
};
foreach hash<auto> i in (options.pairIterator()) {
    Program p = reader(i.value);
    add(i.key + " direct", p.callFunction("direct"));
    add(i.key + " own_class", p.callFunction("own_class"));
    add(i.key + " via_import", p.callFunction("via_import"));
    add(i.key + " via_policy", p.callFunction("via_policy"));
    add(i.key + " via_host_bg", p.callFunction("via_host_bg"));
    add(i.key + " via_host_closure", p.callFunction("via_host_closure", hash<auto> sub () { return host_probe(); }));
    add(i.key + " via_lent", p.callFunction("via_lent", lender));
    add(i.key + " via_own_bg", p.callFunction("via_own_bg"));
    add(i.key + " host_calls_closure", p.callFunction("own_closure")());
    add(i.key + " host_calls_call_ref", p.callFunction("own_call_ref")());
    add(i.key + " host_calls_method", p.callFunction("own_object").m());
    add(i.key + " host_calls_closure_policy", SandboxManager::callWithSystemPolicy(p.callFunction("own_closure")));
}

# a module that is not library code, whose initialization restricted code triggers
{
    Program p(PO_NEW_STYLE | PO_NO_TERMINAL_IO);
    p.parse("string sub load_it(string mod) { try { load_module(mod); return 'loaded'; } "
        "catch (hash<ExceptionInfo> ex) { return ex.err + ': ' + ex.desc; } }", "load");
    string r = p.callFunction("load_it", ARGV[0]);
    if (r != "loaded") {
        throw "LOAD-ERROR", r;
    }
    add("path_init", call_static_method("RecordsProvenanceProbe::Probe", "take", "path_init"));
}

# "accepted", "refused", or "not frozen" for a value that is refused only because it holds an object that is not frozen
string sub judge(code c) {
    try {
        c();
        return "accepted";
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
            rethrow;
        }
        return ex.desc =~ /that is not frozen/ ? "not frozen" : "refused";
    }
}

# the creators that are at the limits of the rule for the objects of a trusted sandbox (qore#6948): how each of the
# methods that judge a published value judges it, called by this code
hash<string, string> sub judged(auto v) {
    list<string> classes = ("DataProvider::AbstractDataProviderType", "DataProvider::AbstractDataField",
        "Qore::StringOutputStream");
    hash<string, string> rv;
    rv.checkPublication = judge(sub () { SandboxManager::checkPublication(v); });
    rv.freezePublishedObjects = judge(sub () { SandboxManager::freezePublishedObjects(v, classes); });
    rv."freezePublishedObjects, strict" = judge(sub () {
        SandboxManager::freezePublishedObjects(v, classes, True);
    });
    # frozen without a check: a value that the publication refused is then refused for its origin
    foreach auto o in (v.typeCode() == NT_LIST ? v : (v,)) {
        if (!SandboxManager::isSharedObject(o)) {
            SandboxManager::shareObject(o, False);
        }
    }
    rv.checkPublishedObjects = judge(sub () { SandboxManager::checkPublishedObjects(v); });
    return rv;
}

# an object of the host that the code of a sandbox creates and keeps
class KeptHolder {
    public {
        auto v;
    }
}
object sub kept_holder() {
    return new KeptHolder();
}

# publishes an object that the code of a trusted sandbox created and still holds, of a class that the publication does
# not freeze: it is registered, and that code can store no code of its own in it
hash<auto> sub kept_object() {
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(manager(True));
    p.importFunction("kept_holder");
    p.parse("our object kept;
object sub make() { return kept = kept_holder(); }
sub store() { kept.v = int sub () { return 1; }; }", "keeper");
    object o = p.callFunction("make");
    SandboxManager::freezePublishedObjects(o, ("Qore::StringOutputStream",));
    bool registered = SandboxManager::isRegisteredObject(o);
    string store = judge(sub () { p.callFunction("store"); });
    return {"registered": registered, "store": store, "holds": exists o.v};
}

{
    hash<string, hash<string, string>> edges;
    SandboxManager isolated = manager(True);
    isolated.setIsolationDomain("records-provenance-tenant");
    hash<string, Program> pgms = {
        "trusted": reader(0, manager(True)),
        "isolated": reader(0, isolated),
        "parse options": reader(PO_NO_FILESYSTEM, manager(True)),
        "untrusted": reader(0, manager(False)),
    };
    foreach hash<auto> i in (pgms.pairIterator()) {
        hash<string, code> paths = {
            "own code": auto sub () { return i.value.callFunction("direct").value; },
            "code of the host": auto sub () { return i.value.callFunction("via_import").value; },
            "a library method": auto sub () { return i.value.callFunction("via_lent", lender).value; },
            # the sandbox of the creator and that of the trusted program govern the creation together
            "closure called by trusted": auto sub () {
                return pgms.trusted.callFunction("via_host_closure", i.value.callFunction("own_closure")).value;
            },
            # one composed sandbox, of the trusted program and the creator, governs the creation
            "composed with trusted": auto sub () {
                composed_with = i.value;
                return pgms.trusted.callFunction("via_composed").value;
            },
        };
        foreach hash<auto> path in (paths.pairIterator()) {
            list<auto> l = path.value();
            edges{i.key + ": " + path.key + ", module class"} = judged(l[0]);
            edges{i.key + ": " + path.key + ", builtin class"} = judged(l[1]);
        }
        # created in SandboxManager::callDetached(): the code of a sandbox that restricts it or that has an isolation
        # domain cannot call it
        foreach hash<auto> path in ({
            "detached": auto sub () { return i.value.callFunction("via_detached").value; },
            "detached library method": auto sub () { return i.value.callFunction("via_lent_detached", lender).value; },
        }.pairIterator()) {
            list<auto> l;
            try {
                l = path.value();
            } catch (hash<ExceptionInfo> ex) {
                results.no_detached{i.key + ": " + path.key} = ex.err;
                continue;
            }
            edges{i.key + ": " + path.key + ", module class"} = judged(l[0]);
            edges{i.key + ": " + path.key + ", builtin class"} = judged(l[1]);
        }
        edges{i.key + ": its class"} = judged(i.value.callFunction("own_object"));
        edges{i.key + ": TreeMap"} = judged(i.value.callFunction("own_tree_map"));
        edges{i.key + ": Queue with its closure"} = judged(i.value.callFunction("own_queue"));
        # one value with the objects of two creators
        edges{i.key + ": with an object of trusted"} =
            judged((pgms.trusted.callFunction("direct").value[0], i.value.callFunction("direct").value[0]));
        edges{i.key + ": with an object of the host"} =
            judged((host_probe().value[0], i.value.callFunction("direct").value[0]));
    }
    results.kept_object = kept_object();
    results.edges = edges;
}

printf("%s\n", make_json(results));
