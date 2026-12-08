#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints whether imports and child Programs are made while the record of a lent Program call cannot be pushed
# (qore#8782): the Program that the call was lent from is not known then, so none is made by any code of the thread,
# also not by module code, whose import from its own Program and child of it are allowed in a lent call that has its
# record, and the debugger of a host Program that allows it is not used for a borrower that allows it too, which it is
# in a lent call that has its record, nor does module code make a debugger or read the variables of a Program; the
# record that a call reference carries is made to fail with
# dbg_fail_next_carried_lent_record(), so this script runs only with a library that has debugging (see
# ../lent-program-imports.qtest)
# args: <sandboxed|restricted> <execution mode of the Programs or "default">

%modern
# a host Program and a borrower that allow the debugger are created
%allow-debugger

%prepend-module-path "${SCRIPT_DIR}"
%requires LentImportsModule

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string kind = ARGV[0] ?? "restricted";
string mode = ARGV[1] ?? "default";

#! the host Program's own code
const HostCode = "%new-style
public string sub pub_own() { return \"pub\"; }
";

#! the code of a host Program that allows the debugger
const DebugHostCode = "%new-style
string sub dbg_id() { return ProgramControl::getProgram().getProgramId() > 0 ? \"debugger\" : \"none\"; }
";

#! the borrower's code: references from the call, called after it, each once with its record and once without it
const CallerCode = "%new-style
string sub t(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
string sub td(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s%s\", ex.err, ex.desc =~ /functional domain: DEBUGGER\\b/ ? \" (DEBUGGER)\" : \"\");
    }
}
hash<auto> sub run(Program hp, code fail_next) {
    hash<auto> rv;
    code mref = hp.getCallReference(\"module_imports_into\");
    rv.\"module code's import from its own Program, with the record\" = t(string sub () {
        return mref(new Program(PO_NEW_STYLE));
    });
    fail_next();
    rv.\"module code's import from its own Program, without the record\" = t(string sub () {
        return mref(new Program(PO_NEW_STYLE));
    });
    rv.\"module code's import from its own Program, with the record again\" = t(string sub () {
        return mref(new Program(PO_NEW_STYLE));
    });
    code cref = hp.getCallReference(\"module_makes_child\");
    rv.\"module code's child of its own Program, with the record\" = t(string sub () { return cref(); });
    fail_next();
    rv.\"module code's child of its own Program, without the record\" = t(string sub () { return cref(); });
    rv.\"module code's child of its own Program, with the record again\" = t(string sub () { return cref(); });
    return rv;
}
# run by a borrower that allows the debugger
hash<auto> sub run_debugger(Program hp, Program hd, code fail_next) {
    hash<auto> rv;
    code dref = hd.getCallReference(\"dbg_id\");
    rv.\"the debugger of the host Program, with the record\" = td(dref);
    fail_next();
    rv.\"the debugger of the host Program, without the record\" = td(dref);
    rv.\"the debugger of the host Program, with the record again\" = td(dref);
    # a debugger made by module code, which every borrower of the call allows
    code bref = hp.getCallReference(\"module_breakpoint\");
    rv.\"a Breakpoint made by module code, with the record\" = td(bref);
    fail_next();
    rv.\"a Breakpoint made by module code, without the record\" = td(bref);
    rv.\"a Breakpoint made by module code, with the record again\" = td(bref);
    # the variables of a Program, which no lent call reads, also without its record
    code vref = hp.getCallReference(\"module_thread_vars\");
    rv.\"get_thread_vars() by module code, with the record\" = td(vref);
    fail_next();
    rv.\"get_thread_vars() by module code, without the record\" = td(vref);
    return rv;
}
";

Program hp(PO_NEW_STYLE);
if (Modes{mode}) {
    hp.setExecMode(Modes{mode});
}
LentImportsModule::importInto(hp);
# only the debug host and the debugging borrower below allow the debugger (%allow-debugger is inherited)
hp.disableParseOptions(PO_ALLOW_DEBUGGER);
hp.parse(HostCode, "hp");

Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.disableParseOptions(PO_ALLOW_DEBUGGER);
p.parse(CallerCode, "caller");

Program hd(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
if (Modes{mode}) {
    hd.setExecMode(Modes{mode});
}
hd.parse(DebugHostCode, "hd");
Program pd(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | PO_ALLOW_DEBUGGER);
if (kind == "sandboxed") {
    pd.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    pd.setExecMode(Modes{mode});
}
pd.parse(CallerCode, "debugging caller");

# runs in this Program, which has the debugging functions of the library, as a system-policy capability, which a
# sandboxed caller may call
# debug-builtin-guard: ../lent-program-imports.qtest runs this script only if Option::HAVE_LIBRARY_DEBUGGING
code fail_next = SandboxManager::createSystemPolicyCall(sub () { call_function("dbg_fail_next_carried_lent_record"); });
hash<auto> rv = p.callFunction("run", hp, fail_next);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("%s: %s\n", i.key, i.value);
}
rv = pd.callFunction("run_debugger", hp, hd, fail_next);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("debugging borrower, %s: %s\n", i.key, i.value);
}
