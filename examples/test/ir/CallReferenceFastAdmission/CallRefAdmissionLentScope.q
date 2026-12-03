#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls through references bound to an object and its method whose creator is the code of a lent-gated class
# (qore#5725, qore#8007):
# - scope: the code of a class that restricted code declared in a Program restricted from the file system (a domain that
#   a host grant lends) makes a reference to a method of a trusted class that changes a shared object; the scope's own
#   code (of the trusted class) calls it in an update scope of the object.  The generic call path makes the call as the
#   creator's call, in the creator's class context, whose frame acts for restricted code in the scope (qore#7795): the
#   change is refused, in every execution mode, and the calls take the generic call path (a reference that the code of
#   a sandboxed Program makes also records its sandbox provenance, which the fast call never takes either; see
#   "sandboxed later, cross-Program" and "restricted caller" below for a creator that becomes restricted code after it
#   made the reference); the same calls of a class that sandboxed code did not declare, in a Program restricted from the
#   file system, take the generic call path too, as the class's lent-domain gate is set
# - gate opened later: a reference that the code of a class made while its Program restricted no lent domain, called
#   again after the Program restricted one (Program::setParseOptions()), which sets the lent-domain gate of its
#   classes: those calls take the generic call path (the reference's creator's restrictions are then no longer the
#   calling code's, which the fast call also requires) and give what the AST interpreter gives
#
# Prints the result of each case.  With the argument "report" (debug builds), it prints instead whether the calls
# through the references took the fast path (dbg_method_reference_fast_calls()).

%modern
%no-child-restrictions

const N = 50;

bool report = ARGV[0] == "report";

#! the tenant's code, which restricted code declares: makes a reference to a method of a shared object
const TenantSource = "%modern
class TenantBox {
    code setRef(object c) {
        return \\c.set();
    }
}

TenantBox sub tenant_box() {
    return new TenantBox();
}
";

#! the trusted library: a shared object whose own code calls a reference in an update scope of it
const LibSource = "%modern
class SharedCache {
    public {
        string v = 'orig';
    }

    #! calls the reference in an update scope of the object; returns the last result
    string update(code r, int n) {
        return Qore::SandboxManager::updateSharedObject(self, string sub () {
            return callIt(r, n);
        });
    }

    #! calls the reference: in a method's frame, as the runtime's fast call of a reference is not made from a closure
    string callIt(code r, int n) {
        string rv;
        for (int i = 0; i < n; ++i) {
            rv = r('tenant');
        }
        return rv;
    }

    #! changes the object
    string set(string val) {
        try {
            v = val;
            return 'changed';
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
}

SharedCache sub new_cache() {
    SharedCache c();
    Qore::SandboxManager::shareObject(c);
    return c;
}
";

#! the code of a class of another Program than the object's: makes references to the object's methods
const MakerSource = "%modern
class Maker {
    static code setRef(object c) {
        return \\c.set();
    }

    static code mRef(object o) {
        return \\o.m();
    }
}
";

#! the code of a restricted Program that calls the update of a shared object of another Program
const RestrictedCallerSource = "%modern
string sub run_update(object c, code r, int n) {
    return c.update(r, n);
}
";

#! the code of the object's Program for the cross-Program gate case
const LaterCallerSource = "%modern
class C {
    int m(int x) {
        return x + 1;
    }
}

C sub make_c() {
    return new C();
}

int sub run(code r, int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
";

#! a class whose reference is made before its Program restricts a lent domain
const LaterSource = "%modern
class C {
    int m(int x) {
        return x + 1;
    }

    static code make(C c) {
        return \\c.m();
    }
}

C sub make_c() {
    return new C();
}

code sub make_ref(C c) {
    return C::make(c);
}

int sub run(code r, int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        t += r(i);
    }
    return t;
}
";

int sub counter() {
    if (!report || !Option::HAVE_LIBRARY_DEBUGGING || !exists_function("dbg_method_reference_fast_calls")) {
        return 0;
    }
    return call_function("dbg_method_reference_fast_calls");
}

#! prints the result of a case, or whether its calls took the fast path
sub result(string label, int before, auto r) {
    int calls = counter() - before;
    if (report) {
        printf("%s: %s\n", label, calls ? "fast" : "generic");
    } else {
        printf("%s: %y\n", label, r);
    }
}

#! runs the scope case: the tenant's class is declared in a Program with the options \a po, sandboxed by a sandbox that
#! restricts its code if \a sandboxed; the sandbox is relaxed before the library is parsed into the Program, so that
#! the caller, the callee and the creator of the reference share the Program and its options
sub run_scope(string label, int po, bool sandboxed) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE | po);
    if (sandboxed) {
        p.setSandboxManager(sm);
    }
    p.parse(TenantSource, "tenant");
    object box = p.callFunction("tenant_box");
    sm.setUncontrolledApiPolicy(True);
    p.parse(LibSource, "library");
    object c = p.callFunction("new_cache");
    code r = box.setRef(c);
    int before = counter();
    string rv = c.update(r, N);
    result(label, before, sprintf("%s, the object: %y", rv, c.v));
}

# a class that restricted code declared in a Program restricted from the file system: its frame refuses the change
run_scope("scope", PO_NO_FILESYSTEM, True);
# the same calls of the code of a class that restricted code did not declare, in a Program restricted from the file
# system: the change is made (the class's frame does not act for restricted code), and the calls take the generic call
# path, as the class's lent-domain gate is set
run_scope("scope, lent gate, not sandboxed", PO_NO_FILESYSTEM, False);
# and in an unrestricted Program: the change is made, and the calls take the fast path
run_scope("scope, unrestricted", 0, False);

# gate opened later: the reference is made, and called, while the Program restricts no lent domain; it is called again
# after the Program restricted the file system
{
    Program p(PO_NEW_STYLE);
    p.parse(LaterSource, "later");
    object o = p.callFunction("make_c");
    code r = p.callFunction("make_ref", o);
    int before = counter();
    int t = p.callFunction("run", r, N);
    result("gate closed", before, t);
    p.setParseOptions(PO_NO_FILESYSTEM);
    before = counter();
    t = p.callFunction("run", r, N);
    result("gate opened later", before, t);
}

# sandboxed later, cross-Program: the class Maker of Program A, which no sandbox governs when it makes the reference
# (so the reference records no sandbox provenance), makes a reference to a method of a shared object of Program B; both
# Programs have the same options, restricted from the file system (the classes of both are lent-gated); then the host
# gives A a sandbox that restricts its code, which makes Maker restricted code (qore_class_private::isRestrictedCode()
# reads it from A when a frame is judged), and changes no options.  The change is made in every mode, also by the AST
# interpreter: the rule of shared objects refuses only a change by restricted code (qore_caller_is_restricted()), which
# finds no restricted Program, sandbox or provenance on the thread's stack and judges the class of the code that makes
# the change (SharedCache), not the class context that the generic call path substitutes for the call (Maker's), whose
# frame only the check of an update scope reads after it; the calls take the generic call path, as Maker's lent-domain
# gate is set
{
    Program a(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    Program b(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    a.parse(MakerSource, "maker");
    b.parse(LibSource, "library");
    object c = b.callFunction("new_cache");
    code r = a.callStaticMethod("Maker", "setRef", c);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    a.setSandboxManager(sm);
    if (a.getParseOptions() != b.getParseOptions()) {
        throw "OPTIONS-ERROR", sprintf("A: %d B: %d", a.getParseOptions(), b.getParseOptions());
    }
    int before = counter();
    string rv = c.update(r, N);
    result("sandboxed later, cross-Program", before, sprintf("%s, the object: %y", rv, c.v));
}

# restricted caller: as above (Maker of Program A makes the reference while A has no sandbox, then A is given a sandbox
# that restricts its code), but the update of B's shared object is called by the code of a Program R that a sandbox
# restricts, which may call it (the opening of the scope checks B and SharedCache only); the change is then made by
# restricted code (R is on the stack), so the update scope judges the frames entered since it opened (qore#7795): the
# generic call path makes the reference's call in Maker's class context, whose frame acts for restricted code, and the
# change is refused in every mode; the fast call, which enters no frame of Maker, takes the generic call path for it, as
# Maker's lent-domain gate is set (else the change would be made: an escalation).  With \a sandbox_a False, Maker is
# not restricted code, and the change is made (R's own frame is below the scope and does not count)
sub run_restricted_caller(string label, bool sandbox_a) {
    Program a(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    Program b(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    a.parse(MakerSource, "maker");
    b.parse(LibSource, "library");
    object c = b.callFunction("new_cache");
    code r = a.callStaticMethod("Maker", "setRef", c);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    if (sandbox_a) {
        a.setSandboxManager(sm);
    }
    SandboxManager rsm();
    rsm.setFilesystemDefaultPolicy(True);
    rsm.setNetworkDefaultPolicy(True);
    Program rp(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    rp.setSandboxManager(rsm);
    rp.parse(RestrictedCallerSource, "restricted caller");
    if (a.getParseOptions() != b.getParseOptions() || rp.getParseOptions() != b.getParseOptions()) {
        throw "OPTIONS-ERROR", sprintf("A: %d B: %d R: %d", a.getParseOptions(), b.getParseOptions(),
            rp.getParseOptions());
    }
    int before = counter();
    string rv = rp.callFunction("run_update", c, r, N);
    result(label, before, sprintf("%s, the object: %y", rv, c.v));
}

run_restricted_caller("restricted caller", True);
run_restricted_caller("restricted caller, creator not restricted", False);

# gate opened later, cross-Program: the class Maker of Program A makes a reference to a method of an object of Program
# B, which B's code calls; both Programs restrict no lent domain; then A restricts the file system, which sets the
# lent-domain gate of Maker (and opens the process-wide gate of the owner rules), while B's options, which the calling
# code has, are unchanged, so that the reference's creator's restrictions are still the calling code's: the calls after
# take the generic call path, which makes them in Maker's class context, as the fast call reads the gate when it is
# called
{
    Program a(PO_NEW_STYLE);
    Program b(PO_NEW_STYLE);
    a.parse(MakerSource, "maker");
    b.parse(LaterCallerSource, "caller");
    object o = b.callFunction("make_c");
    code r = a.callStaticMethod("Maker", "mRef", o);
    int before = counter();
    int t = b.callFunction("run", r, N);
    result("gate closed, cross-Program", before, t);
    a.setParseOptions(PO_NO_FILESYSTEM);
    before = counter();
    t = b.callFunction("run", r, N);
    result("gate opened later, cross-Program", before, t);
}
