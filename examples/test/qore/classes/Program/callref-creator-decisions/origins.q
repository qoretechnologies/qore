#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by callref-creator-decisions.qtest: prints the answers of the decisions about the calling code for references and
# closures that code of a sandboxed Program creates in a special place, as
# "place|-|caller|reference or closure|decision=answer ..." lines

%modern
%no-child-restrictions
%requires CallRefDecisions

%ifdef QoreDebug

const CreatorCode = "
code sub reference(object o) { return \\o.dbgCallerDecisions(); }
code sub closure(object o) { return hash<auto> sub () { return o.dbgCallerDecisions(); }; }
";

SandboxManager sub new_sandbox(string domain) {
    SandboxManager sm();
    sm.setIsolationDomain(domain);
    return sm;
}

# trusted code with a sandbox lets another sandboxed Program create them in a detached call: only its own sandbox is
# left out
Program creator(PO_NEW_STYLE);
creator.setSandboxManager(new_sandbox("creator-domain"));
creator.parse(CreatorCode, "creator");

Program governed(PO_NEW_STYLE);
{
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    governed.setSandboxManager(sm);
}
governed.parse("
code sub create(Program p, string kind, object o) {
    return SandboxManager::callDetached(code sub () { return p.callFunction(kind, o); });
}
", "governed");

# a module that a sandboxed Program loads by path is code of this Program, and has its sandbox
Program loader(PO_NEW_STYLE);
{
    SandboxManager sm = new_sandbox("creator-domain");
    sm.setFilesystemDefaultPolicy(True);
    loader.setSandboxManager(sm);
}
loader.parse("%requires " + get_script_dir() + "/loaded/LoadedByPath.qm
code sub create(string kind, object o) { return kind == 'reference' ? loaded_reference(o) : loaded_closure(o); }
", "loader");

Program tenant(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | PO_NO_FILESYSTEM);
tenant.setSandboxManager(new_sandbox("tenant-domain"));
tenant.parse("hash<auto> sub call(code c) { return c(); }", "tenant");

hash<string, string> names = {
    get_thread_call_stack()[0].programid: "host",
    creator.getProgramId(): "creator",
    loader.getProgramId(): "loader",
    tenant.getProgramId(): "tenant",
    lib_program_id(): "lib",
};

string sub get_text(string key, auto value) {
    if (key =~ /program(_id)?$/) {
        return value == -1 ? "none" : names{value} ?? "unknown";
    }
    if (value.typeCode() == NT_BOOLEAN) {
        return value ? "yes" : "no";
    }
    return value.val() ? string(value) : "-";
}

LentCaller lent();
foreach string kind in ("reference", "closure") {
    hash<string, code> places = {
        "detached call": governed.callFunction("create", creator, kind, lent),
        "module loaded by path": loader.callFunction("create", kind, lent),
    };
    foreach hash<auto> i in (places.pairIterator()) {
        hash<string, hash<auto>> answers = {
            "host": i.value(),
            "tenant": tenant.callFunction("call", i.value),
        };
        foreach hash<auto> j in (answers.pairIterator()) {
            printf("%s|-|%s|%s|%s\n", i.key, j.key, kind, foldl $1 + " " + $2,
                (map sprintf("%s=%s", $1.key, get_text($1.key, $1.value)), j.value.pairIterator()));
        }
    }
}
%endif
