#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# calls a host capability from the module code of a restricted caller Program (qore#8840)
# args: <execution mode of the caller Program or "default">

%modern
%requires Rmec

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = shift ARGV;
%ifdef QoreDebug
code raw_dbg_builtin = \dbg_caller_app_id();
%else
code raw_dbg_builtin = int sub () { return -2; };
%endif
# the capability runs the debug function with the elevated policy of the host
code cap = SandboxManager::createSystemPolicyCall(raw_dbg_builtin);
int host_id = raw_dbg_builtin();

# a caller with restrictions: its calls of module code set the module call state
Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION | PO_NO_EXTERNAL_INFO);
SandboxManager mgr();
mgr.setUncontrolledApiPolicy(True);
p.setSandboxManager(mgr);
if (exists Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse("%requires Rmec
int sub direct(code c) { return c(); }
int sub viaModule(code c) { return Rmec::callCap(c); }
int sub moduleApp() { return Rmec::app(); }", "caller");
int caller_id = p.getProgramId();
if (host_id <= 0 || caller_id <= 0 || caller_id == host_id) {
    throw "PREMISE-ERROR", sprintf("expected distinct positive IDs; host=%d, caller=%d", host_id, caller_id);
}

string sub who(int id) {
    return id == host_id ? "host" : (id == caller_id ? "caller" : sprintf("other(%d)", id));
}

# the capability acts for the host, called directly by the caller's code or by the module code that it calls
printf("direct: %s\n", who(p.callFunction("direct", cap)));
printf("module: %s\n", who(p.callFunction("viaModule", cap)));
# the module code that is not elevated runs for the caller's application
printf("module-own: %s\n", who(p.callFunction("moduleApp")));
