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
#   "sandboxed later" and "restricted caller" below for a creator that becomes restricted code after it made the
#   reference); the same calls of a class that sandboxed code did not declare, whose Program is restricted from the file
#   system after the class made the reference, take the generic call path too, as the class's lent-domain gate is set
# - the library of the shared object is parsed into a Program of its own, which restricts no functional domain: the code
#   of a Program that restricts one, and is not a module's, neither shares an object nor opens an update scope of a
#   shared object (qore#9015; "restricted library").  The fast call requires that the reference's creator had, when it
#   made the reference, the restrictions that the calling code has, so the cases whose calls only the lent-domain gate
#   keeps from the fast path make the reference first and restrict the creator's Program afterwards, which sets the gate
#   of its classes; a case with the same calls and no restriction takes the fast path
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

#! the trusted library: a shared object whose own code calls a reference in an update scope of it; parsed into a
#! Program that restricts no functional domain, else its code can do neither (qore#9015)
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

SharedCache sub make_cache() {
    return new SharedCache();
}

SharedCache sub new_cache() {
    SharedCache c = make_cache();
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

#! returns a sandbox that restricts the code of its Program
SandboxManager sub restricting_sandbox() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    return sm;
}

#! returns a Program with the code of the trusted library, which restricts no functional domain
Program sub library_program() {
    Program p(PO_NEW_STYLE);
    p.parse(LibSource, "library");
    return p;
}

#! runs a scope case: the class of the tenant, in a Program of its own, makes a reference to a method of the shared
#! object of the library's Program, which calls it in an update scope of the object
/** @param sandboxed the tenant's Program is restricted from the file system and sandboxed before its code is parsed, so
    that restricted code declares the class
    @param later_po the options that the tenant's Program restricts after its class made the reference
*/
sub run_scope(string label, bool sandboxed, int later_po = 0) {
    Program lib = library_program();
    Program p(PO_NEW_STYLE | (sandboxed ? PO_NO_FILESYSTEM : 0));
    if (sandboxed) {
        p.setSandboxManager(restricting_sandbox());
    }
    p.parse(TenantSource, "tenant");
    object box = p.callFunction("tenant_box");
    object c = lib.callFunction("new_cache");
    code r = box.setRef(c);
    if (later_po) {
        p.setParseOptions(later_po);
    }
    int before = counter();
    string rv = c.update(r, N);
    result(label, before, sprintf("%s, the object: %y", rv, c.v));
}

# a class that restricted code declared in a Program restricted from the file system: its frame refuses the change
run_scope("scope", True);
# the same calls of the code of a class that restricted code did not declare, whose Program is restricted from the file
# system after the class made the reference: the change is made (the class's frame does not act for restricted code),
# and the calls take the generic call path, as the class's lent-domain gate is set
run_scope("scope, lent gate, not sandboxed", False, PO_NO_FILESYSTEM);
# and in an unrestricted Program: the change is made, and the calls take the fast path
run_scope("scope, unrestricted", False);

# restricted library: the library's code in a Program restricted from the file system, which no sandbox governs and
# which is no module's, neither shares its object nor opens an update scope of it when the host shared the object
# (qore#9015): both are refused before a reference is called, in every mode, and the object keeps its value
if (!report) {
    Program p(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    p.parse(LibSource, "restricted library");
    string rv = "shared";
    try {
        p.callFunction("new_cache");
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    printf("restricted library, share: %y\n", rv);

    object c = p.callFunction("make_cache");
    SandboxManager::shareObject(c);
    Program a(PO_NEW_STYLE);
    a.parse(MakerSource, "maker");
    try {
        rv = c.update(a.callStaticMethod("Maker", "setRef", c), N);
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    printf("restricted library, update scope: %y\n", sprintf("%s, the object: %y", rv, c.v));
}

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

# sandboxed later, cross-Program: the class Maker of Program A, which restricts nothing and which no sandbox governs
# when it makes the reference (so the reference records no sandbox provenance, and the restrictions of its creator are
# those of the calling code), makes a reference to a method of a shared object of Program B; then the host restricts A
# from the file system, which sets the lent-domain gate of Maker, and gives A a sandbox that restricts its code, which
# makes Maker restricted code (qore_class_private::isRestrictedCode() reads it from A when a frame is judged); B, whose
# code calls the reference, restricts nothing.  The change is made in every mode, also by the AST interpreter: the rule
# of shared objects refuses only a change by restricted code (qore_caller_is_restricted_for_shared_objects()), which
# finds no restricted Program, sandbox or provenance on the thread's stack and judges the class of the code that makes
# the change (SharedCache) and its Program (B), not the class context that the generic call path substitutes for the
# call (Maker's), whose frame only the check of an update scope reads after it; the calls take the generic call path, as
# Maker's lent-domain gate is set
{
    Program a(PO_NEW_STYLE);
    a.parse(MakerSource, "maker");
    Program b = library_program();
    object c = b.callFunction("new_cache");
    code r = a.callStaticMethod("Maker", "setRef", c);
    a.setParseOptions(PO_NO_FILESYSTEM);
    a.setSandboxManager(restricting_sandbox());
    int before = counter();
    string rv = c.update(r, N);
    result("sandboxed later, cross-Program", before, sprintf("%s, the object: %y", rv, c.v));
}

# restricted caller: as above (Maker of Program A makes the reference while A has no sandbox and restricts nothing, then
# A is restricted from the file system and given a sandbox that restricts its code), but the update of B's shared object
# is called by the code of a Program R that a sandbox restricts, which may call it (the opening of the scope checks B
# and SharedCache only); the change is then made by restricted code (R is on the stack), so the update scope judges the
# frames entered since it opened (qore#7795): the generic call path makes the reference's call in Maker's class context,
# whose frame acts for restricted code, and the change is refused in every mode; the fast call, which enters no frame of
# Maker, takes the generic call path for it, as Maker's lent-domain gate is set (else the change would be made: an
# escalation).  With \a sandbox_a False, Maker is not restricted code, and the change is made (R's own frame is below
# the scope and does not count).  With \a lent False, A stays as it was: the change is made, and the calls take the
# fast path, so that only A's restriction keeps those of the other two cases from it
sub run_restricted_caller(string label, bool sandbox_a, bool lent = True) {
    Program a(PO_NEW_STYLE);
    a.parse(MakerSource, "maker");
    Program b = library_program();
    object c = b.callFunction("new_cache");
    code r = a.callStaticMethod("Maker", "setRef", c);
    if (lent) {
        a.setParseOptions(PO_NO_FILESYSTEM);
    }
    if (sandbox_a) {
        a.setSandboxManager(restricting_sandbox());
    }
    Program rp(PO_NEW_STYLE);
    rp.setSandboxManager(restricting_sandbox());
    rp.parse(RestrictedCallerSource, "restricted caller");
    int before = counter();
    string rv = rp.callFunction("run_update", c, r, N);
    result(label, before, sprintf("%s, the object: %y", rv, c.v));
}

run_restricted_caller("restricted caller", True);
run_restricted_caller("restricted caller, creator not restricted", False);
run_restricted_caller("restricted caller, no lent gate", False, False);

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
