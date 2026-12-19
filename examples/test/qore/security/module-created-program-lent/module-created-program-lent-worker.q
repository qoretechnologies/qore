#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of module-created-program-lent.qtest (qore#8703): the objects, closures and destructors of a Program that
# the code of a module created run for the caller that uses them: code restricted from external information, with a
# sandbox, is refused the information that the module's Program would give the host; takes the execution mode of the
# Programs that it creates as its argument and prints one "<case>=ok" line per check, or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires ModuleCreatedProgramProbe

const Refused = "INVALID-FUNCTION-ACCESS";
const Allowed = "ALLOWED";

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
    "string sub t_direct() { return ModuleCreatedProgramProbe::Maker::direct(); }\n";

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

# the module creates its Program while the host, which is not restricted, uses it first
ModuleCreatedProgramProbe::Maker::init(mode);

# a Program of the host, of which the module makes a child with its ProgramControl
Program host(PO_MODERN);
host.parse("%modern\n", "host");
ModuleCreatedProgramProbe::Maker::initControl(host, mode);

# the host's own use of the module's Program: the code of the Program answers for the host
check("unrestricted-method", Allowed, ModuleCreatedProgramProbe::Maker::callMethod());
check("unrestricted-closure", Allowed, ModuleCreatedProgramProbe::Maker::callClosure());
check("unrestricted-nested", Allowed, ModuleCreatedProgramProbe::Maker::callNested());
check("unrestricted-returned-closure", Allowed, ModuleCreatedProgramProbe::Maker::returnClosure()());
check("unrestricted-returned-object", Allowed, ModuleCreatedProgramProbe::Maker::returnObject().read());
check("unrestricted-drop", Allowed, ModuleCreatedProgramProbe::Maker::dropObject());
check("unrestricted-direct", Allowed, ModuleCreatedProgramProbe::Maker::direct());
check("unrestricted-control", Allowed, ModuleCreatedProgramProbe::Maker::callControlChild());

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

# the calls above are over: the host's use of the module's Program is as before
check("after-method", Allowed, ModuleCreatedProgramProbe::Maker::callMethod());
check("after-closure", Allowed, ModuleCreatedProgramProbe::Maker::callClosure());
check("after-nested", Allowed, ModuleCreatedProgramProbe::Maker::callNested());
check("after-drop", Allowed, ModuleCreatedProgramProbe::Maker::dropObject());

# the module releases its objects before its Program
ModuleCreatedProgramProbe::Maker::cleanup();

printf("%s", (map $1 + "\n", results).join(""));
