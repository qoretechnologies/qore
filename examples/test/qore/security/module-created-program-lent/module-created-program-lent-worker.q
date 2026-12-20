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
# the temporary directories of the two restricted callers: existing directories of the test's own (its argument)
string TempDir1 = ARGV[1] + DirSep + "tenant-1";
string TempDir2 = ARGV[1] + DirSep + "tenant-2";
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
    "string sub t_direct() { return ModuleCreatedProgramProbe::Maker::direct(); }\n"
    "string sub t_who() { return ModuleCreatedProgramProbe::Maker::who(); }\n"
    "string sub t_relay(code c) { return ModuleCreatedProgramProbe::Maker::relay(c); }\n"
    "string sub t_run() { return ModuleCreatedProgramProbe::Maker::runProbe(); }\n"
    "code sub mk_closure() { return string sub() { return ModuleCreatedProgramProbe::Maker::who(); }; }\n";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the function of the restricted Program; returns the error if it raises one
string sub call(Program sb, string name, *auto arg) {
    try {
        return exists arg ? sb.callFunction(name, arg) : sb.callFunction(name);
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

# the calls above are over: the host's use of the module's Program is as before
check("after-method", Allowed, ModuleCreatedProgramProbe::Maker::callMethod());
check("after-closure", Allowed, ModuleCreatedProgramProbe::Maker::callClosure());
check("after-nested", Allowed, ModuleCreatedProgramProbe::Maker::callNested());
check("after-drop", Allowed, ModuleCreatedProgramProbe::Maker::dropObject());

# the module releases its objects before its Program
ModuleCreatedProgramProbe::Maker::cleanup();

printf("%s", (map $1 + "\n", results).join(""));
