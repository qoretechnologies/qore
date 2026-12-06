#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# runs RsoM::all() from a caller Program (qore#8670)
# args: <sandboxed|restricted|unrestricted> <execution mode of the caller Program or "default"> <temp dir>

%modern

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string kind = shift ARGV;
string mode = shift ARGV;
string tmp = shift ARGV;
Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION
    | (kind != "unrestricted" ? PO_NO_EXTERNAL_INFO : 0));
SandboxManager mgr();
if (kind == "sandboxed") {
    p.setSandboxManager(mgr);
}
p.setTempDir(tmp);
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse("%requires RsoM\nsub t(string tmp) { RsoM::all(tmp); }", "caller");
p.callFunction("t", tmp);
