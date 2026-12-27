# Copyright (C) 2026 Qore Technologies, s.r.o.
# host of operator-element-limits.qtest (qore#10192)
%modern
%no-child-restrictions
%requires TrustedOps
# usage: case-host.q <ast|ir|jit|tiered> <own.q> <cases>: runs each case in a sandboxed Program with its interrupt pending
our SandboxManager sm();
our Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.setExecMode({"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}{shift ARGV});
p.setSandboxManager(sm);
p.parse(File::readTextFile(shift ARGV), "own");
foreach string line in (File::readTextFile(shift ARGV).split("\n")) {
    if (!line) {
        continue;
    }
    list<string> c = line.split(" ");
    auto a = p.callFunction("make_arg", c[1], c[2].toInt());
    sm.requestInterrupt();
    try {
        printf("%s %s: %s\n", c[0], c[2], p.callFunction(c[0], a).toString());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s %s: %s: %s\n", c[0], c[2], ex.err, ex.desc);
    }
    sm.clearInterrupt();
}
