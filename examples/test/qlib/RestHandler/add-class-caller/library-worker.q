#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of RestHandlerAddClassLibrary.qtest: who can add a REST class to a handler that library code created or
# through library code, and what two threads get that add classes with the same name; prints "<case>=<result>".  The
# argument is the execution mode of the Programs that it creates (default: ast)

%modern

%requires RestHandler
%requires AddClassTrusted

#! the code of each sandboxed Program
const SandboxCode = "
class TenantClass inherits RestHandler::AbstractRestClass {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    string name() {
        return n;
    }
}

object sub make(string n) { return new TenantClass(n); }
object sub handler() { return new RestHandler::RestHandler(); }
nothing sub add(object to, object cls) { to.addClass(cls); }
auto sub call(code c) { return c(); }
object sub maker() { return new AddClassTrusted::Maker(); }
object sub build(object m) { return AddClassTrusted::Builds::make(m); }
object sub build_own(object m) { return AddClassTrusted::Builds::makeOwn(m); }
nothing sub load() { load_module('AddClassInit'); }
";

#! the execution modes of the Programs
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! a REST class of the host
class HostClass inherits AbstractRestClass {
    private {
        string n;
    }

    constructor(string n) {
        self.n = n;
    }

    string name() {
        return n;
    }
}

#! returns a sandboxed Program
Program sub sandbox(string mode, *string domain) {
    Program p(PO_NEW_STYLE);
    p.setExecMode(Modes{mode});
    p.loadModule("RestHandler");
    p.loadModule("AddClassTrusted");
    p.parse(SandboxCode, "sandboxed");
    SandboxManager sm();
    if (exists domain) {
        sm.setIsolationDomain(domain);
    }
    sm.setFilesystemDefaultPolicy(True);
    p.setSandboxManager(sm);
    return p;
}

#! calls the code and returns the error, or "added"
string sub result(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "added";
}

#! the result of a sandboxed Program that adds a class of its own
string sub add_by(Program p, object to, string name) {
    object cls = p.callFunction("make", name);
    return result(sub () { p.callFunction("add", to, cls); });
}

#! adds the class when the start is given
nothing sub add_in_thread(RestHandler to, HostClass cls, Counter start, Queue results) {
    start.waitForZero();
    results.push(result(sub () { to.addClass(cls); }));
}

nothing sub show(string what, string value) {
    printf("%s=%s\n", what, value);
}

#! tells which module called the code, and whether its code is library code
string sub caller() {
    *hash<ImmediateCallerInfo> info = SandboxManager::getImmediateCaller();
    return info ? sprintf("module=%s library=%y", info.module ?? "none", info.library) : "unknown";
}

string mode = ARGV[0] ?? "ast";

Program a = sandbox(mode, "a");
Program a2 = sandbox(mode, "a");
Program no_domain = sandbox(mode);

show("module-build", AddClassTrusted::call(string sub () { return caller(); }));

# a handler that a trusted build of library code creates, which code of domain "a" enters
AddClassTrusted::Maker host_maker();
object built = a.callFunction("build_own", host_maker);
show("build-state", host_maker.state);
show("build-a", add_by(a, built, "t"));
show("build-a2", add_by(a2, built, "t"));
show("build-host", result(sub () { built.addClass(new HostClass("h")); }));

# the same build creates the handler with an object of a sandbox without a domain
object maker = no_domain.callFunction("maker");
object built_for = a.callFunction("build", maker);
show("build-other-state", maker.state);
show("build-other-a", add_by(a, built_for, "t"));
show("build-other-a2", add_by(a2, built_for, "t"));
show("build-other-host", result(sub () { built_for.addClass(new HostClass("h")); }));

# a handler that library code creates in its initialization, which code of domain "a" starts
a.callFunction("load");
Program user(PO_NEW_STYLE);
user.setExecMode(Modes{mode});
user.parse("%requires AddClassInit
string sub state() { return AddClassInit::get_state(); }
object sub handler() { return AddClassInit::get_handler(); }
auto sub call(code c) { return AddClassInit::call(c); }
", "user");
show("module-init", user.callFunction("call", string sub () { return caller(); }));
object kept = user.callFunction("handler");
show("init-state", user.callFunction("state"));
show("init-a", add_by(a, kept, "t"));
show("init-a2", add_by(a2, kept, "t"));
show("init-host", result(sub () { kept.addClass(new HostClass("h")); }));

# the controls: a handler of a Program of the domain
object own = a.callFunction("handler");
show("own-a", add_by(a, own, "t1"));
show("own-a2", add_by(a2, own, "t2"));
show("own-other", add_by(no_domain, own, "t3"));

# a closure of the host that the sandbox calls: it adds a class of the sandbox by itself, or through library code
RestHandler rest();
object direct = a.callFunction("make", "direct");
object through = a.callFunction("make", "through");
show("closure-direct", result(sub () { a.callFunction("call", sub () { rest.addClass(direct); }); }));
show("closure-library", result(sub () { a.callFunction("call", sub () { AddClassTrusted::add(rest, through); }); }));
HostClass host_cls("host");
show("closure-library-host-class",
    result(sub () { a.callFunction("call", sub () { AddClassTrusted::add(rest, host_cls); }); }));
show("closure-names", rest.registeredClassNames().join(","));

# threads that add classes with the same name to one handler at the same time: one is added, and it is served
int added = 0;
int refused = 0;
int served = 0;
for (int i = 0; i < 50; ++i) {
    RestHandler to();
    list<HostClass> classes = (new HostClass("same"), new HostClass("same"), new HostClass("same"),
        new HostClass("same"));
    Counter start(1);
    Queue results();
    background add_in_thread(to, classes[0], start, results);
    background add_in_thread(to, classes[1], start, results);
    background add_in_thread(to, classes[2], start, results);
    background add_in_thread(to, classes[3], start, results);
    start.dec();
    for (int j = 0; j < 4; ++j) {
        string rv = results.get(60s);
        if (rv == "added") {
            ++added;
        } else if (rv == "RESTHANDLER-ERROR") {
            ++refused;
        }
    }
    if (*AbstractRestClass cls = to.subClass("same", {})) {
        if (cls === to.class_hash.same) {
            ++served;
        }
    }
}
show("threads", sprintf("added=%d refused=%d served=%d", added, refused, served));

# the objects and Programs are not released: their order does not matter here
flush();
exit(0);
