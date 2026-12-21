#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints what the code of a host Program answers when trusted code calls a reference that carries the record of a lent
# Program call and the record cannot be pushed (qore#8782): the code that the reference runs enters the code of a
# Program that module code created (qore#8703) and calls another Program with Program::callFunction(), and each of
# these entries decides a record of its own while no record of the borrower is known (lent_program_info_failed); the
# decision must fail closed, as the code answers for a borrower that is not known, and not take the path of trusted
# code with no lent call on the thread; a reference that the code gets then from another Program with
# Program::getCallReference() carries a record decided in the same way, so it answers for a borrower that is not known
# also when trusted code calls it after the call (a record that the fast path for trusted code decided would carry
# none, and the reference would answer for the host); the record that the reference carries is made to fail with
# dbg_fail_next_carried_lent_record(), so this script runs only with a library that has debugging (see
# ../module-created-program-lent.qtest)
# args: <sandboxed|restricted> <execution mode of the Programs>

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires ModuleCreatedProgramProbe

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

const Opts = PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION;

#! the host Program's code: enter_module_program() and call_other() probe a function of the external information
#! domain in their own code, then in the code of a Program that they enter: the Program that the module created,
#! through a method of its object, and another Program, in a lent call; ref_other() returns a reference to the probe
#! of another Program that Program::getCallReference() gives, which carries the record that a lent call of that
#! Program would make; a reference made by name with mkref() in a lent call of this Program carries the record of the
#! call
const HostCode = "%modern\n%requires ModuleCreatedProgramProbe\n"
    "string sub probe() {\n"
    "    try { getuid(); return \"ALLOWED\"; } catch (hash<ExceptionInfo> ex) { return ex.err; }\n"
    "}\n"
    "string sub enter_module_program() {\n"
    "    string own = probe();\n"
    "    object o = ModuleCreatedProgramProbe::Maker::returnObject();\n"
    "    string inner = o.read();\n"
    "    return own + \" \" + inner;\n"
    "}\n"
    "string sub call_other(Program other) {\n"
    "    string own = probe();\n"
    "    string inner = other.callFunction(\"probe\");\n"
    "    return own + \" \" + inner;\n"
    "}\n"
    "code sub ref_other(Program other) { return other.getCallReference(\"probe\"); }\n"
    "code sub mkref(string name) { return get_call_reference(name); }\n";

#! the code of another Program, which is not restricted
const OtherCode = "%modern\n"
    "string sub probe() {\n"
    "    try { getuid(); return \"ALLOWED\"; } catch (hash<ExceptionInfo> ex) { return ex.err; }\n"
    "}\n";

#! the borrower's code: it gets a reference to a function of the host Program by name in a lent call of it
const CallerCode = "%modern\n"
    "code sub getref(Program hp, string name) { return hp.callFunction(\"mkref\", name); }\n";

string kind = ARGV[0] ?? "restricted";
ExecMode mode = Modes{ARGV[1] ?? ""} ?? EM_AST;

#! makes the next record that a call reference carries on this thread fail to be pushed
sub fail_next() {
    # debug-builtin-guard: ../module-created-program-lent.qtest runs this script only if Option::HAVE_LIBRARY_DEBUGGING
    call_function("dbg_fail_next_carried_lent_record");
}

#! calls the reference as trusted code; returns the error if it raises one
string sub call_ref(code c, *Program other) {
    try {
        return other ? c(other) : c();
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

#! calls the reference to ref_other() as trusted code, then the reference to the other Program's probe that it
#! returned, after the call: what the probe answers when trusted code calls it; returns the error if one is raised
string sub call_returned_ref(code c, Program other) {
    try {
        code r = c(other);
        return r();
    } catch (hash<ExceptionInfo> ex) {
        return "raised " + ex.err;
    }
}

# the module creates its Program while the host, which is not restricted, uses it first
ModuleCreatedProgramProbe::Maker::init(mode);

Program hp(Opts);
hp.setExecMode(mode);
hp.parse(HostCode, "hp");

Program other(Opts);
other.setExecMode(mode);
other.parse(OtherCode, "other");

# code restricted from external information, with or without a sandbox
Program p(Opts | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p.setSandboxManager(new SandboxManager());
}
p.setExecMode(mode);
p.parse(CallerCode, "caller");

code mref = p.callFunction("getref", hp, "enter_module_program");
code oref = p.callFunction("getref", hp, "call_other");
code rref = p.callFunction("getref", hp, "ref_other");

list<string> results;

# the host's own call: its code and the code that it enters are not restricted
push results, "host's own call of the module's Program: " + hp.callFunction("enter_module_program");
# the reference answers for the borrower whose record it carries
push results, "module's Program, with the record: " + call_ref(mref);
# without the record, no borrower is known: the host Program's code and the module's Program that it enters answer
# for a borrower that is not known (fails closed)
fail_next();
push results, "module's Program, without the record: " + call_ref(mref);
push results, "module's Program, with the record again: " + call_ref(mref);

push results, "host's own call of another Program: " + hp.callFunction("call_other", other);
push results, "another Program, with the record: " + call_ref(oref, other);
fail_next();
push results, "another Program, without the record: " + call_ref(oref, other);
push results, "another Program, with the record again: " + call_ref(oref, other);

# a reference that the code of the call gets from another Program: with the record, it carries the record that a lent
# call of that Program makes for the borrower; without it, the record of a borrower that is not known (fails closed),
# not none, so trusted code that calls it after the call gets what the borrower would; the host's own reference
# carries none
push results, "host's own reference to another Program: " + call_returned_ref(hp.getCallReference("ref_other"), other);
push results, "reference to another Program, with the record: " + call_returned_ref(rref, other);
fail_next();
push results, "reference to another Program, without the record: " + call_returned_ref(rref, other);
push results, "reference to another Program, with the record again: " + call_returned_ref(rref, other);

# the calls above are over: nothing of them is left on the thread
push results, "host's own call of the module's Program after: " + hp.callFunction("enter_module_program");

# the module releases its objects before its Program
ModuleCreatedProgramProbe::Maker::cleanup();

printf("%s", (map $1 + "\n", results).join(""));
