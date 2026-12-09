#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child process of the rows of ConnectionSchemeInitDeadlock.qtest (qore#9062)
# usage: scheme-init-deadlock.q <getScheme|getSchemeEx|getLoadAll|module-waiter> <sandbox|trusted>
#
# A background thread loads SchemeInitDeadlockY, whose initialization holds the lock of the module loader until the
# host's pending initialization of "sid" runs, and then registers a scheme, which takes the lock of the scheme
# registry.  The main thread makes the lookup; the pending initialization opens the gate and loads
# SchemeInitDeadlockZ, which takes the lock of the module loader.  A lookup that runs the initialization holding the
# lock of the registry deadlocks with the background thread; one that releases it completes.  The steps are ordered
# with counters only, so the deadlock, when there is one, is certain.
#
# module-waiter: the main thread runs the pending initialization of "sid" itself; it waits until a background thread
# runs the initialization of SchemeInitDeadlockW, which holds the lock of the module loader and looks up "sid", and
# then loads SchemeInitDeadlockZ.  A lookup that waits for the initialization of "sid" while its thread holds the
# lock of the module loader deadlocks; one that does not wait leaves "sid" unresolved and completes.
#
# getLoadAll trusted: first, a sandboxed getLoadAll(), with nothing pending, must not certify the cache as fully
# loaded: the trusted getLoadAll() after it still loads the modules of SchemeMap (AftershipRestClient for
# "aftership").
%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/scheme-init-deadlock"
%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires ConnectionProvider
%requires SchemeInitDeadlockSync

const SandboxSource = "%modern
%requires ConnectionProvider
bool sub call(string what, string scheme) {
    switch (what) {
        case \"getLoadAll\": return ConnectionSchemeCache::getLoadAll().hasKey(scheme);
        case \"getScheme\": return exists ConnectionSchemeCache::getScheme(scheme);
        case \"getSchemeEx\": return exists ConnectionSchemeCache::getSchemeEx(scheme);
    }
    throw \"ARG-ERROR\", what;
}
";

string what = ARGV[0];
string who = ARGV[1];

# a trusted getLoadAll() loads the modules of all schemes of SchemeMap: they are loaded before the steps, so that the
# time of the steps is that of the lookup alone; the parent's bound for a deadlock starts at "ready"
if (what == "getLoadAll" && who == "trusted") {
    # a sandboxed getLoadAll() first, which must not certify the cache as fully loaded
    Program sp(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS);
    SandboxManager sm();
    sp.setSandboxManager(sm);
    sp.parse(SandboxSource, "sandbox");
    printf("certify sandbox: %y\n", sp.callFunction("call", "getLoadAll", "aftership"));
    printf("certify trusted: %y\n", ConnectionSchemeCache::getLoadAll().hasKey("aftership"));
    printf("certify module: %y\n", get_module_hash().hasKey("AftershipRestClient"));
}
printf("ready\n");
flush();

if (what == "module-waiter") {
    Counter waiter_done(1);
    string waiter_result;
    ConnectionSchemeCache::registerPendingScheme("sid", sub () {
        background sub () {
            on_exit waiter_done.dec();
            try {
                load_module("SchemeInitDeadlockW");
                waiter_result = "loaded";
            } catch (hash<ExceptionInfo> ex) {
                waiter_result = sprintf("%s: %s", ex.err, ex.desc);
            }
        }();
        # the background thread holds the lock of the module loader now
        SchemeInitDeadlockSync::in_y.waitForZero();
        load_module("SchemeInitDeadlockZ");
        ConnectionSchemeCache::registerScheme("sid", HttpConnection::ConnectionScheme);
    });
    bool found = exists ConnectionSchemeCache::getScheme("sid");
    waiter_done.waitForZero();
    printf("lookup: %y\n", found);
    printf("loader: %s\n", waiter_result);
    printf("waiter lookup: %y\n", SchemeInitDeadlockSync::lookup);
    return;
}

Counter loader_done(1);
string loader_result;
background sub () {
    on_exit loader_done.dec();
    try {
        load_module("SchemeInitDeadlockY");
        loader_result = "loaded";
    } catch (hash<ExceptionInfo> ex) {
        loader_result = sprintf("%s: %s", ex.err, ex.desc);
    }
}();
# the background thread holds the lock of the module loader now
SchemeInitDeadlockSync::in_y.waitForZero();

ConnectionSchemeCache::registerPendingScheme("sid", sub () {
    SchemeInitDeadlockSync::gate.dec();
    load_module("SchemeInitDeadlockZ");
    ConnectionSchemeCache::registerScheme("sid", HttpConnection::ConnectionScheme);
});

Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS);
if (who == "sandbox") {
    SandboxManager sm();
    # the host's initialization loads its module under the sandbox's policies
    sm.setFilesystemDefaultPolicy(True);
    p.setSandboxManager(sm);
}
p.parse(SandboxSource, "sandbox");
string result;
try {
    result = sprintf("%y", p.callFunction("call", what, "sid"));
} catch (hash<ExceptionInfo> ex) {
    result = sprintf("%s: %s", ex.err, ex.desc);
}
loader_done.waitForZero();
hash<auto> cache = ConnectionSchemeCache::get();
printf("lookup: %s\n", result);
printf("loader: %s\n", loader_result);
printf("sid: %y sid-y: %y\n", exists cache.sid, exists cache."sid-y");
