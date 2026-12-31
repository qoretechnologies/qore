#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the answers of library code that asks who calls it, one line for each question, for callers and creators of
# call references with and without a sandbox; run by ../callref-creator-questions.qtest

%modern

%requires CallerQuestions
%requires FsUtil

const TenantCode = "
%modern
object sub make() { return new Asked(); }
code sub reference(object o) { return \\o.ask(); }
code sub closure(object o) { return hash<auto> sub () { return o.ask(); }; }
code sub build_reference(object o) { return \\o.askInBuild(); }
code sub build_closure(object o) { return hash<auto> sub () { return o.askInBuild(); }; }
code sub output_reference(object o) { return \\o.write(); }
code sub output_closure(object o) { return nothing sub () { o.write(); }; }
code sub thread_reference(object o) { return \\o.askInThread(); }
code sub thread_closure(object o) { return hash<auto> sub () { return o.askInThread(); }; }
code sub pool_reference(object o) { return \\o.askInPool(); }
code sub pool_closure(object o) { return hash<auto> sub () { return o.askInPool(); }; }
code sub callback_reference(object o) { return \\o.callBack(); }
code sub callback_closure(object o) { return hash<auto> sub (code c) { return o.callBack(c); }; }
hash<auto> sub run(code c) { return c(); }
hash<auto> sub ask(object o) { return o.ask(); }
";

# holds the temporary directories of the Programs
our TmpDir tmpdir();

our hash<string, string> names = {get_thread_call_stack()[0].programid: "host"};

Program sub new_program(string name, int po, bool sandboxed) {
    Program p(PO_NEW_STYLE | po);
    p.loadModule("CallerQuestions");
    if (sandboxed) {
        SandboxManager sm();
        sm.setIsolationDomain(name + "-domain");
        p.setSandboxManager(sm);
    }
    string dir = tmpdir.path + DirSep + name;
    mkdir(dir);
    p.setTempDir(dir);
    p.parse(TenantCode, name);
    names{p.getProgramId()} = name;
    return p;
}

string sub get_text(string key, auto value) {
    if (!exists value) {
        return "none";
    }
    if (value.typeCode() == NT_HASH) {
        return sprintf("%s,module=%s,library=%y,restricted=%y", names{value.program_id} ?? "other",
            value.module ?? "none", value.library, value.restricted);
    }
    if (key == "temp_dir") {
        return basename(value);
    }
    return key == "program" ? names{value} ?? "other" : sprintf("%s", value.typeCode() == NT_BOOLEAN
        ? (value ? "yes" : "no")
        : value);
}

sub show(string label, code c) {
    hash<auto> h;
    try {
        h = c();
    } catch (hash<ExceptionInfo> ex) {
        printf("%s|error|%s\n", label, ex.err);
        return;
    }
    show_answers(label, h);
}

sub show_answers(string label, hash<auto> h) {
    map printf("%s|%s|%s\n", label, $1.key, get_text($1.key, $1.value)), h.pairIterator();
}

foreach hash<auto> i in ({"plain": 0, "no database": PO_NO_DATABASE}.pairIterator()) {
    hash<string, Program> programs = {
        "host": new_program("creator-host", 0, False),
        "tenant": new_program("creator", i.value, True),
    };
    Program other = new_program("caller", 0, True);
    hash<string, object> objects = {
        "host's": new Asked(),
        "creator's": programs.tenant.callFunction("make"),
        "caller's": other.callFunction("make"),
    };
    # the calls of the callers themselves
    foreach hash<auto> o in (objects.pairIterator()) {
        show((i.key, "-", "host", o.key, "direct").join("|"), hash<auto> sub () { return o.value.ask(); });
        show((i.key, "-", "tenant", o.key, "direct").join("|"),
            hash<auto> sub () { return other.callFunction("ask", o.value); });
    }
    foreach hash<auto> p in (programs.pairIterator()) {
        foreach hash<auto> o in (objects.pairIterator()) {
            foreach string kind in (("reference", "closure")) {
                code c = p.value.callFunction(kind, o.value);
                foreach string runner in (("host", "tenant")) {
                    show((i.key, p.key, runner, o.key, kind).join("|"), hash<auto> sub () {
                        return runner == "host" ? c() : other.callFunction("run", c);
                    });
                }
            }
        }
    }
}

Program creator = new_program("creator", 0, True);
Program caller = new_program("caller", 0, True);
Asked asked();

# the library asks in a thread or a task that it starts for the call
foreach hash<auto> i in ({"thread": "thread_", "thread pool": "pool_"}.pairIterator()) {
    foreach string kind in (("reference", "closure")) {
        code c = creator.callFunction(i.value + kind, asked);
        foreach string runner in (("host", "tenant")) {
            show((i.key, "tenant", runner, "host's", kind).join("|"), hash<auto> sub () {
                return runner == "host" ? c() : caller.callFunction("run", c);
            });
        }
    }
}

# the library calls the code of another sandbox, which asks
foreach string kind in (("reference", "closure")) {
    code c = creator.callFunction("callback_" + kind, asked);
    code callback = caller.callFunction("closure", asked);
    show(("callback", "tenant", "host", "host's", kind).join("|"), hash<auto> sub () { return c(callback); });
}

# called here, as the top-level code of a Program calls a reference without a frame of its own; also when the library's
# code asks in a trusted build of its own, where no Program is the caller
foreach hash<auto> i in ({"top level": "", "trusted build": "build_"}.pairIterator()) {
    foreach string kind in (("reference", "closure")) {
        code c = creator.callFunction(i.value + kind, asked);
        hash<auto> h = c();
        show_answers((i.key, "tenant", "host", "host's", kind).join("|"), h);
    }
}

# what the library writes for the call is the output of its caller
Queue output();
creator.setOutput(output);
foreach string kind in (("reference", "closure")) {
    code c = creator.callFunction("output_" + kind, asked);
    c();
    printf("output|tenant|host|host's|%s|output|%s\n", kind, output.empty() ? "elsewhere" : output.get().text);
}
