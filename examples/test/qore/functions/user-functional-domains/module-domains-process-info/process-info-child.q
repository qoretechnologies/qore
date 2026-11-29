#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of module-domains-process-info.qtest: a Program restricted from external information and an
# unrestricted one load a test module in the order given and read the process-information variables through it
# (qore#6954)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode of the Programs> <order: restricted-first | unrestricted-first> <module: name or path>
#       <namespace of the module>
# prints one line per Program: what the module's code reads for it, then the Program's own ENV value

%modern

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT};

const VarName = "Q6954_PROCESS_INFO_VAR";

string mode = ARGV[0];
string order = ARGV[1];
string mod = ARGV[2];
string ns = ARGV[3];

string sub run_program(string label, int po) {
    Program p(PO_NEW_STYLE | po);
    p.setExecMode(Modes{mode});
    try {
        p.loadModule(mod);
        p.parse(sprintf("string sub t() { return %s::get_info(%y) + \" own ENV=\" + (ENV.%s ?? \"-\") "
            "+ \" own ARGV=\" + ARGV.size(); }", ns, VarName, VarName), label);
        return sprintf("%s: %s", label, p.callFunction("t"));
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s: %s", label, ex.err, ex.desc);
    }
}

list<string> out = ();
if (order == "restricted-first") {
    push out, run_program("restricted", PO_NO_EXTERNAL_INFO);
    push out, run_program("unrestricted", 0);
} else {
    push out, run_program("unrestricted", 0);
    push out, run_program("restricted", PO_NO_EXTERNAL_INFO);
}
# a module loaded first by a restricted Program also gives a Program created later with the restriction nothing
push out, run_program("restricted-after", PO_NO_EXTERNAL_INFO);
printf("%s\n", out.join("\n"));
