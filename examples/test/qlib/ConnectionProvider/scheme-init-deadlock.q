#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the child process of the rows of ConnectionSchemeInitDeadlock.qtest (qore#9062)
# usage: scheme-init-deadlock.q <getScheme|getSchemeEx|getLoadAll|module-waiter|cycle|own|failed-mark> \
#     <sandbox|trusted>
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
# cycle: two pending schemes whose initializations look each other up (as sandboxed code), each run by a thread of
# its own; each initialization makes its lookup only when both run (counters).  Whichever lookup comes first waits;
# the other finds that the thread that it would wait for waits for its own initialization, and does not wait.  So
# both threads end in either
# order, and the waiting one is woken only by the end of the other's run: a run whose end does not wake the waiters,
# or a lookup that waits regardless of the cycle, never ends.
#
# own: an initialization that looks up its own scheme does not wait for itself.
#
# failed-mark: an initialization that fails for a sandbox's lookup leaves no mark of its run: a lookup of another
# thread runs it again and resolves the scheme, rather than waiting for a run that has ended.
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

#! the sandboxed Program of the cycle rows
our *Program cycle_sp;

if (what == "cycle") {
    # the lookups in the initializations are made by sandboxed code: a trusted lookup that does not wait checks the
    # provider index without the lock and then the cache again, where it can find the scheme that the other
    # initialization registered meanwhile, so whether it waited would not be visible
    # the initializations reach the sandboxed Program through a global variable: a closure registered in the
    # process-wide registry that captures a sandboxed Program is refused (qore#6948)
    cycle_sp = new Program(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS);
    SandboxManager sm();
    cycle_sp.setSandboxManager(sm);
    cycle_sp.parse(SandboxSource, "sandbox");
    Counter a_started(1);
    Counter s_started(1);
    *bool t_found_a;
    *bool w_found_s;
    ConnectionSchemeCache::registerPendingScheme("sid-a", sub () {
        a_started.dec();
        s_started.waitForZero();
        w_found_s = cycle_sp.callFunction("call", "getScheme", "sid");
        ConnectionSchemeCache::registerScheme("sid-a", HttpConnection::ConnectionScheme);
    });
    ConnectionSchemeCache::registerPendingScheme("sid", sub () {
        s_started.dec();
        a_started.waitForZero();
        t_found_a = cycle_sp.callFunction("call", "getScheme", "sid-a");
        ConnectionSchemeCache::registerScheme("sid", HttpConnection::ConnectionScheme);
    });
    printf("ready\n");
    flush();
    Counter w_done(1);
    background sub () {
        on_exit w_done.dec();
        ConnectionSchemeCache::getScheme("sid-a");
    }();
    ConnectionSchemeCache::getScheme("sid");
    w_done.waitForZero();
    hash<auto> cache = ConnectionSchemeCache::get();
    printf("lookup: True\n");
    printf("cycle: sid %y sid-a %y\n", exists cache.sid, exists cache."sid-a");
    # exactly one of the lookups made in the initializations waited and resolved its scheme
    printf("cycle one resolved: %y\n", t_found_a != w_found_s);
    return;
}

if (what == "own") {
    *bool found;
    ConnectionSchemeCache::registerPendingScheme("sid", sub () {
        found = exists ConnectionSchemeCache::getScheme("sid");
        ConnectionSchemeCache::registerScheme("sid", HttpConnection::ConnectionScheme);
    });
    printf("ready\n");
    flush();
    bool rv = exists ConnectionSchemeCache::getScheme("sid");
    printf("lookup: %y\n", rv);
    printf("own lookup: %y\n", found);
    return;
}

if (what == "failed-mark") {
    ConnectionSchemeCache::registerPendingScheme("sid", sub () {
        if (SandboxManager::isSandboxed()) {
            throw "SANDBOX-INIT-FAILED", "the initialization fails for a sandbox";
        }
        ConnectionSchemeCache::registerScheme("sid", HttpConnection::ConnectionScheme);
    });
    Program sp(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_CHILD_PO_RESTRICTIONS);
    SandboxManager sm();
    sp.setSandboxManager(sm);
    sp.parse(SandboxSource, "sandbox");
    try {
        sp.callFunction("call", "getScheme", "sid");
        printf("sandbox: no exception\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("sandbox: %s\n", ex.err);
    }
    printf("ready\n");
    flush();
    Queue q();
    background sub () {
        q.push(exists ConnectionSchemeCache::getScheme("sid"));
    }();
    printf("lookup: %y\n", q.get());
    return;
}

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
