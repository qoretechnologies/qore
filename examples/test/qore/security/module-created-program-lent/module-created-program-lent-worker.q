#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-created-program-lent.qtest (qore#8703): the objects, closures and destructors of a Program that
# the code of a module created run for the caller that uses them: code restricted from external information, with a
# sandbox, is refused the information that the module's Program would give the host, and the code of such a Program
# that it enters is refused the operations that a lent Program call refuses (qore#8782); takes the execution mode of
# the Programs that it creates as its argument and prints one "<case>=ok" line per check, or
# "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires ModuleCreatedProgramProbe

const Refused = "INVALID-FUNCTION-ACCESS";
const Allowed = "ALLOWED";

#! the operations that the code of a Program that module code created makes when it is entered through an object
#! method or a closure (qore#8782), in the order they are checked
const Ops = ("debugger", "control", "child", "independent", "create_object", "deserialize", "callref");

#! the results of the operations for the host, which is not restricted: each one is made
const HostOps = {
    "debugger": "debugger",
    "control": "target-marker",
    "child": "made",
    "independent": "made",
    "create_object": "ser-value",
    "deserialize": "ser-value",
    "callref": "made",
};

#! the results of the operations for code restricted from external information that does not allow the debugger: the
#! code of the Program runs in a lent call (qore#8703), so the DEBUGGER domain of its own code is decided for the
#! borrower, no ProgramControl operation is made (also by the module code that it calls), no child of its own Program
#! is made (an independent Program is), no object of its own classes is created by name or from data, and the
#! reference that it makes by name carries the record of the call
const RestrictedOps = {
    "debugger": "INVALID-FUNCTION-ACCESS (DEBUGGER)",
    "control": "getGlobalVariable: PROGRAM-ERROR",
    "child": "PROGRAM-ERROR",
    "independent": "made",
    "create_object": "CREATE-OBJECT-ERROR",
    "deserialize": "CREATE-OBJECT-ERROR",
    "callref": "made",
};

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
    "string sub t_ops_closure(string op) { return ModuleCreatedProgramProbe::Maker::opsClosure(op); }\n";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the function of the restricted Program; returns the error if it raises one
string sub call(Program sb, string name) {
    try {
        return sb.callFunction(name);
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

# a method that fails leaves nothing behind: the record of the restricted call is removed with the exception
check("restricted-throwing", "INNER-ERROR", call(sb, "t_throwing"));

# the restricted code enters the same code: the operations that a lent call refuses are refused, and the reference that
# the code makes by name carries the record of the call, so it answers for the restricted code also when the host,
# which is not restricted, calls it after the call (qore#8782)
foreach string entry in (Entries) {
    foreach string op in (Ops) {
        check("restricted-ops-" + entry + "-" + op, RestrictedOps{op}, callArg(sb, "t_ops_" + entry, op));
    }
    check("restricted-ops-" + entry + "-callref-later", Refused, callLastRef());
}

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
