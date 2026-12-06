#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# runs RsaM::all() from a sandboxed caller Program (qore#8682)
# args: <execution mode of the caller Program or "default">

%modern

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = shift ARGV;
Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION | PO_NO_EXTERNAL_INFO);
SandboxManager mgr();
# the code of RsaB reads the application with an uncontrolled API of the debug library
mgr.setUncontrolledApiPolicy(True);
p.setSandboxManager(mgr);
if (exists Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse("%requires RsaM\nsub t(int id) { RsaM::all(id); }", "caller");
p.callFunction("t", p.getProgramId());
