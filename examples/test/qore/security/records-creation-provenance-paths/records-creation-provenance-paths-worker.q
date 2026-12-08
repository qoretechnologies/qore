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

# the code of a reader: its own code, the host's functions that it imported, the objects that the host lends it and
# the code that it gives the host
const ReaderSource = "%requires DataProvider
hash<auto> sub direct() {
    return {'q': !SandboxManager::recordsCreationProvenance(),
        'value': (new DataProvider::HashDataType('records-provenance-probe'), new StringOutputStream())};
}
hash<auto> sub via_import() { return host_probe(); }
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
";

Program sub reader(int po, *SandboxManager sm) {
    Program p(PO_NEW_STYLE | po);
    foreach string f in (("host_probe", "host_policy_probe", "host_bg_probe")) {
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

printf("%s\n", make_json(results));
