#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints what builtins that look at the parse options of the running code do when a reference or a closure of a
# sandboxed Program leads to them: <creator>|<runner>|<target>|<kind>|<result>|<options of the runner afterwards>;
# run by ../callref-creator-questions.qtest

%modern

%requires CallerOptions

const TenantCode = "
%modern
code sub option_reference() { return \\Program::hasParseOption(); }
code sub option_closure() { return bool sub (string name) { return Program::hasParseOption(name); }; }
code sub object_reference() { return \\create_object(); }
code sub object_closure() { return object sub (string name) { return create_object(name); }; }
code sub object_args_reference() { return \\create_object_args(); }
code sub object_args_closure() { return object sub (string name) { return create_object_args(name); }; }
hash<auto> sub run(code c, string arg) {
    bool before = Program::hasParseOption('no-thread-control');
    hash<auto> rv;
    try {
        rv.value = c(arg);
    } catch (hash<ExceptionInfo> ex) {
        rv.value = ex.err;
    }
    rv.restored = before == Program::hasParseOption('no-thread-control');
    return rv;
}
hash<auto> sub through(bool trusted, code c, string arg) { return CallerOptions::Runner::run(trusted, c, arg); }
";

const Restrictions = {
    "restricted": PO_NO_THREAD_CONTROL | PO_NO_FILESYSTEM,
    "unrestricted": 0,
};

Program sub new_program(string name, int po) {
    Program p(PO_NEW_STYLE | po);
    p.loadModule("CallerOptions");
    p.setSandboxManager(new SandboxManager());
    p.parse(TenantCode, name);
    return p;
}

hash<auto> sub host_run(code c, string arg) {
    bool before = Program::hasParseOption("no-thread-control");
    hash<auto> rv;
    try {
        rv.value = c(arg);
    } catch (hash<ExceptionInfo> ex) {
        rv.value = ex.err;
    }
    rv.restored = before == Program::hasParseOption("no-thread-control");
    return rv;
}

string sub get_text(auto value) {
    switch (value.typeCode()) {
        case NT_OBJECT: return value.className();
        case NT_BOOLEAN: return value ? "set" : "not set";
    }
    return sprintf("%s", value);
}

foreach hash<auto> i in (Restrictions.pairIterator()) {
    Program creator = new_program("creator", i.value);
    # with the restrictions that the creator does not have
    Program other = new_program("other", Restrictions{i.key == "restricted" ? "unrestricted" : "restricted"});
    hash<string, code> runners = {
        "host": hash<auto> sub (code c, string arg) { return host_run(c, arg); },
        "other sandbox": hash<auto> sub (code c, string arg) { return other.callFunction("run", c, arg); },
        "library": hash<auto> sub (code c, string arg) { return creator.callFunction("through", False, c, arg); },
        "trusted build": hash<auto> sub (code c, string arg) { return creator.callFunction("through", True, c, arg); },
    };
    foreach hash<auto> r in (runners.pairIterator()) {
        foreach hash<auto> t in ({
            "option": "no-thread-control",
            "object": "File",
            "object_args": "File",
        }.pairIterator()) {
            foreach string kind in (("reference", "closure")) {
                code run = r.value;
                hash<auto> h = run(creator.callFunction(t.key + "_" + kind), t.value);
                printf("%s|%s|%s|%s|%s|%s\n", i.key, r.key, t.key, kind, get_text(h.value),
                    h.restored ? "as before" : "changed");
            }
        }
    }
}
