#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints whether imports and child Programs are made while the record of a lent Program call cannot be pushed
# (qore#8782): the Program that the call was lent from is not known then, so none is made by any code of the thread,
# also not by module code, whose import from its own Program is allowed in a lent call that has its record; the
# record that a call reference carries is made to fail with dbg_fail_next_carried_lent_record(), so this script runs
# only with a library that has debugging (see ../lent-program-imports.qtest)
# args: <sandboxed|restricted> <execution mode of the Programs or "default">

%modern

%prepend-module-path "${SCRIPT_DIR}"
%requires LentImportsModule

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string kind = ARGV[0] ?? "restricted";
string mode = ARGV[1] ?? "default";

#! the host Program's own code
const HostCode = "%new-style
public string sub pub_own() { return \"pub\"; }
Program sub make_child(int po) { return new Program(po); }
";

#! the borrower's code: references from the call, called after it, each once with its record and once without it
const CallerCode = "%new-style
string sub t(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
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
    code cref = hp.getCallReference(\"make_child\");
    rv.\"a child Program with PO_NO_USER_API, with the record\" = t(string sub () {
        cref(PO_NEW_STYLE | PO_NO_USER_API);
        return \"made\";
    });
    fail_next();
    rv.\"a child Program, without the record\" = t(string sub () {
        cref(PO_NEW_STYLE);
        return \"made\";
    });
    fail_next();
    rv.\"a child Program with PO_NO_USER_API, without the record\" = t(string sub () {
        cref(PO_NEW_STYLE | PO_NO_USER_API);
        return \"made\";
    });
    return rv;
}
";

Program hp(PO_NEW_STYLE);
if (Modes{mode}) {
    hp.setExecMode(Modes{mode});
}
LentImportsModule::importInto(hp);
hp.parse(HostCode, "hp");

Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse(CallerCode, "caller");

# runs in this Program, which has the debugging functions of the library, as a system-policy capability, which a
# sandboxed caller may call
# debug-builtin-guard: ../lent-program-imports.qtest runs this script only if Option::HAVE_LIBRARY_DEBUGGING
code fail_next = SandboxManager::createSystemPolicyCall(sub () { call_function("dbg_fail_next_carried_lent_record"); });
hash<auto> rv = p.callFunction("run", hp, fail_next);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("%s: %s\n", i.key, i.value);
}
