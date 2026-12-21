#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-created-program-lent.qtest (qore#8703): the objects, closures and destructors of a Program that
# the code of a module created run for the caller that uses them: code restricted from external information, with a
# sandbox, is refused the information that the module's Program would give the host, and the code of such a Program
# that it enters is refused the operations that a lent Program call refuses (qore#8782), also the DEBUGGER domain
# unless the caller allows the debugger; takes the execution mode of the Programs that it creates as its argument and
# prints one "<case>=ok" line per check, or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires ModuleCreatedProgramProbe

const Refused = "INVALID-FUNCTION-ACCESS";
# the temporary directories of the two restricted callers: existing directories of the test's own (its argument)
string TempDir1 = ARGV[1] + DirSep + "tenant-1";
string TempDir2 = ARGV[1] + DirSep + "tenant-2";
const Allowed = "ALLOWED";

#! the operations that the code of a Program that module code created makes when it is entered through an object
#! method or a closure (qore#8782), in the order they are checked
const Ops = ("debugger", "control", "debug_program", "child", "independent", "import", "create_object", "deserialize",
    "callref");

#! a refusal of an operation: the error and a fragment of its description, which names the check that refused it
hashdecl Refusal {
    #! the error, after the prefix of the module's helper for its own operations
    string err;
    #! a fragment of the description
    string desc;
}

#! the results of the operations for the host, which is not restricted: each one is made
const HostOps = {
    "debugger": "debugger",
    "control": "target-marker",
    "debug_program": "removed",
    "child": "made",
    "independent": "made",
    "import": "imported",
    "create_object": "ser-value",
    "deserialize": "ser-value",
    "callref": "made",
};

#! the results of the operations for code restricted from external information that does not allow the debugger: the
#! code of the Program runs in a lent call (qore#8703), so the DEBUGGER domain of its own code is decided for the
#! borrower, no ProgramControl or DebugProgram operation is made (also by the module code that it calls), no child of
#! its own Program is made (an independent Program is), nothing is imported from it, no object of its own classes is
#! created by name or from data, and the reference that it makes by name carries the record of the call
const RestrictedOps = {
    "debugger": <Refusal>{"err": "INVALID-FUNCTION-ACCESS", "desc": "functional domain: DEBUGGER"},
    "control": <Refusal>{
        "err": "getGlobalVariable: PROGRAM-ERROR",
        "desc": "cannot call ProgramControl::getGlobalVariable() in a call of a Program for code restricted from "
            "external information",
    },
    "debug_program": <Refusal>{
        "err": "removeProgram: PROGRAM-ERROR",
        "desc": "cannot call DebugProgram::removeProgram() in a call of a Program for code restricted from external "
            "information",
    },
    "child": <Refusal>{
        "err": "PROGRAM-ERROR",
        "desc": "cannot create a child Program of a Program in a call of that Program",
    },
    "independent": "made",
    "import": <Refusal>{
        "err": "FUNCTION-IMPORT-ERROR",
        "desc": "cannot import function 'probe' from a Program in a call of that Program",
    },
    "create_object": <Refusal>{
        "err": "CREATE-OBJECT-ERROR",
        "desc": "an object of class 'Ser' cannot be created by name, from data or by C++ code",
    },
    "deserialize": <Refusal>{
        "err": "CREATE-OBJECT-ERROR",
        "desc": "an object of class 'Ser' cannot be created by name, from data or by C++ code",
    },
    "callref": "made",
};

#! the results of the operations for code restricted from external information that allows the debugger: the
#! DEBUGGER domain of the Program's code is decided for the borrower, which allows it; the other operations are
#! refused as for a borrower that does not allow the debugger
const DebuggingOps = RestrictedOps + {"debugger": "debugger"};

#! the ways into the code of the Program of the operations: a method of its object, its closure
const Entries = ("method", "closure");

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the restricted Program: each function makes one use of the module's Program and returns what the
#! probe of its code said
const SandboxCode = "%modern\n%requires ModuleCreatedProgramProbe\n"
    "string sub t_method() { return ModuleCreatedProgramProbe::Maker::callMethod(); }\n"
    "string sub t_closure() { return ModuleCreatedProgramProbe::Maker::callClosure(); }\n"
    "string sub t_nested() { return ModuleCreatedProgramProbe::Maker::callNested(); }\n"
    "string sub t_returned_closure() { code c = ModuleCreatedProgramProbe::Maker::returnClosure(); return c(); }\n"
    "string sub t_returned_object() { return ModuleCreatedProgramProbe::Maker::returnObject().read(); }\n"
    "string sub t_returned_nested() { return ModuleCreatedProgramProbe::Maker::returnNested().read(); }\n"
    "string sub t_throwing() { return ModuleCreatedProgramProbe::Maker::callThrowingMethod(); }\n"
    "string sub t_drop() { return ModuleCreatedProgramProbe::Maker::dropObject(); }\n"
    "string sub t_control() { return ModuleCreatedProgramProbe::Maker::callControlChild(); }\n"
    "string sub t_direct() { return ModuleCreatedProgramProbe::Maker::direct(); }\n"
    "string sub t_ops_method(string op) { return ModuleCreatedProgramProbe::Maker::opsMethod(op); }\n"
    "string sub t_ops_closure(string op) { return ModuleCreatedProgramProbe::Maker::opsClosure(op); }\n"
    "string sub t_who() { return ModuleCreatedProgramProbe::Maker::who(); }\n"
    "string sub t_relay(code c) { return ModuleCreatedProgramProbe::Maker::relay(c); }\n"
    "string sub t_run() { return ModuleCreatedProgramProbe::Maker::runProbe(); }\n"
    "code sub mk_closure() { return string sub() { return ModuleCreatedProgramProbe::Maker::who(); }; }\n";

#! runs the operations of the code of the Program of the operations for the restricted Program, through each way into
#! the code, and checks their results; the reference that the code makes by name answers for the restricted Program,
#! also when the host, which is not restricted, calls it after the call
sub checkRestrictedOps(string prefix, Program rp, hash<auto> expected) {
    foreach string entry in (Entries) {
        foreach string op in (Ops) {
            checkOp(prefix + "-ops-" + entry + "-" + op, expected{op}, callArg(rp, "t_ops_" + entry, op));
        }
        check(prefix + "-ops-" + entry + "-callref-later", Refused, callLastRef());
    }
}

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! checks the result of an operation: a refusal must give its error and the fragment of its description, so that the
#! same error from another check does not pass
sub checkOp(string name, auto expected, string actual) {
    if (expected.typeCode() != NT_HASH) {
        check(name, expected, actual);
        return;
    }
    hash<Refusal> r = expected;
    string prefix = r.err + ": ";
    bool ok = actual.equalPartial(prefix) && actual.find(r.desc, prefix.size()) >= 0;
    push results, name + "=" + (ok ? "ok" : sprintf("expected %y with %y, got %y", prefix, r.desc, actual));
}

#! calls the function of the restricted Program; returns the error if it raises one
string sub call(Program sb, string name, *auto arg) {
    try {
        return exists arg ? sb.callFunction(name, arg) : sb.callFunction(name);
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

#! calls the function of the restricted Program with an argument; returns the error if it raises one
string sub callArg(Program sb, string name, string arg) {
    try {
        return sb.callFunction(name, arg);
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

#! runs an operation of the Program of the operations for the caller of this function
string sub hostOp(string entry, string op) {
    return entry == "method"
        ? ModuleCreatedProgramProbe::Maker::opsMethod(op)
        : ModuleCreatedProgramProbe::Maker::opsClosure(op);
}

#! calls the reference that the last "callref" operation made, as the host; returns the error if it raises one
string sub callLastRef() {
    try {
        code c = ModuleCreatedProgramProbe::Maker::opsLastRef();
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

# the module creates its Program while the host, which is not restricted, uses it first
ModuleCreatedProgramProbe::Maker::init(mode);

# a Program of the host, of which the module makes a child with its ProgramControl
Program host(PO_MODERN);
host.parse("%modern\n", "host");
ModuleCreatedProgramProbe::Maker::initControl(host, mode);

# the module creates the Program of the operations that a lent call refuses (qore#8782)
ModuleCreatedProgramProbe::Maker::initOps(mode);

# the host's own use of the module's Program: the code of the Program answers for the host
check("unrestricted-method", Allowed, ModuleCreatedProgramProbe::Maker::callMethod());
check("unrestricted-closure", Allowed, ModuleCreatedProgramProbe::Maker::callClosure());
check("unrestricted-nested", Allowed, ModuleCreatedProgramProbe::Maker::callNested());
check("unrestricted-returned-closure", Allowed, ModuleCreatedProgramProbe::Maker::returnClosure()());
check("unrestricted-returned-object", Allowed, ModuleCreatedProgramProbe::Maker::returnObject().read());
check("unrestricted-drop", Allowed, ModuleCreatedProgramProbe::Maker::dropObject());
check("unrestricted-direct", Allowed, ModuleCreatedProgramProbe::Maker::direct());
check("unrestricted-control", Allowed, ModuleCreatedProgramProbe::Maker::callControlChild());

# the host enters the code of the Program of the operations: each one is made, and the reference that its code makes
# by name answers for the host when the host calls it later
foreach string entry in (Entries) {
    foreach string op in (Ops) {
        check("unrestricted-ops-" + entry + "-" + op, HostOps{op}, hostOp(entry, op));
    }
    check("unrestricted-ops-" + entry + "-callref-later", Allowed, callLastRef());
}

# code restricted from external information, with a sandbox
Program sb(PO_MODERN | PO_NO_EXTERNAL_INFO);
sb.setSandboxManager(new SandboxManager());
sb.setExecMode(mode);
sb.parse(SandboxCode, "sandbox");

check("restricted-direct-control", Refused, call(sb, "t_direct"));
check("restricted-method", Refused, call(sb, "t_method"));
check("restricted-closure", Refused, call(sb, "t_closure"));
check("restricted-nested", Refused, call(sb, "t_nested"));
check("restricted-returned-closure", Refused, call(sb, "t_returned_closure"));
check("restricted-returned-object", Refused, call(sb, "t_returned_object"));
check("restricted-returned-nested", Refused, call(sb, "t_returned_nested"));
check("restricted-drop", Refused, call(sb, "t_drop"));
check("restricted-control", Refused, call(sb, "t_control"));

# two restricted callers, each with a temporary directory of its own: the caller that re-enters the module's Program
# from inside a call of the Program that another caller made is its own borrower (qore#8703): the first caller's
# record is not kept for it
Program sb2(PO_MODERN | PO_NO_EXTERNAL_INFO);
sb2.setSandboxManager(new SandboxManager());
sb2.setExecMode(mode);
sb2.setTempDir(TempDir2);
sb2.parse(SandboxCode, "sandbox2");
sb.setTempDir(TempDir1);

check("one-caller-who", TempDir1, call(sb, "t_who"));
check("other-caller-who", TempDir2, call(sb2, "t_who"));
# the closure belongs to the second caller and is run by the Program's code for the first one: it sees the second
# caller's directory, and the Program's code sees the first caller's again after the closure returns
check("two-callers-relay", TempDir2 + "|" + TempDir1, call(sb, "t_relay", sb2.callFunction("mk_closure")));
check("two-callers-relay-reversed", TempDir1 + "|" + TempDir2, call(sb2, "t_relay", sb.callFunction("mk_closure")));
# the closure of the first caller runs for the first caller: the answer of a caller that re-enters the Program is the
# same with or without the record that the dedupe skips (control row for the two-caller rows above; it cannot tell the
# skipped record from a stacked one, the two-caller rows are what the dedupe by borrower is checked with)
check("same-caller-relay", TempDir1 + "|" + TempDir1, call(sb, "t_relay", sb.callFunction("mk_closure")));

# code that module code adds to its long-lived Program and runs while a restricted caller is on the stack would run
# with no record of the caller (the commit and run switches push none): the code-creation check refuses the parse
# instead, so no such code runs for a restricted caller (see the limits in design/sandbox-provenance.md)
check("unrestricted-reparse", Allowed, ModuleCreatedProgramProbe::Maker::runProbe());
check("restricted-reparse-refused", "raised SANDBOX-ACCESS-ERROR", call(sb, "t_run"));

# a method that fails leaves nothing behind: the record of the restricted call is removed with the exception
check("restricted-throwing", "INNER-ERROR", call(sb, "t_throwing"));

# the restricted code enters the same code: the operations that a lent call refuses are refused, and the reference that
# the code makes by name carries the record of the call, so it answers for the restricted code also when the host,
# which is not restricted, calls it after the call (qore#8782)
checkRestrictedOps("restricted", sb, RestrictedOps);

# code restricted from external information, with a sandbox, that allows the debugger: the DEBUGGER domain of the
# code that it enters is decided for it, so it is allowed; every other operation is refused as above
Program dsb(PO_MODERN | PO_NO_EXTERNAL_INFO | PO_ALLOW_DEBUGGER);
dsb.setSandboxManager(new SandboxManager());
dsb.setExecMode(mode);
dsb.parse(SandboxCode, "debugging sandbox");
checkRestrictedOps("debugging", dsb, DebuggingOps);

# the calls above are over: the host's use of the module's Program is as before
check("after-method", Allowed, ModuleCreatedProgramProbe::Maker::callMethod());
check("after-closure", Allowed, ModuleCreatedProgramProbe::Maker::callClosure());
check("after-nested", Allowed, ModuleCreatedProgramProbe::Maker::callNested());
check("after-drop", Allowed, ModuleCreatedProgramProbe::Maker::dropObject());
foreach string op in (Ops) {
    check("after-ops-method-" + op, HostOps{op}, hostOp("method", op));
}
check("after-ops-method-callref-later", Allowed, callLastRef());

# the module releases its objects before its Program
ModuleCreatedProgramProbe::Maker::cleanup();

printf("%s", (map $1 + "\n", results).join(""));
