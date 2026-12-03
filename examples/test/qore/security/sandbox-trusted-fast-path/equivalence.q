#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374): in a process that never creates a sandbox, the checks that
# classify the calling code give the same answers with the trusted-only fast path as with the full checks, in every
# context that the process has, and the fast path makes no full check; prints its findings, one per line

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider

%include checks.ql

#! a hang guard only, never a timing assertion
const HangGuard = 20s;

#! the source of the checks for the child Programs; FP_CHECKS gives the file to a program compiled with qcc
string ChecksSource = "%modern\n" + ReadOnlyFile::readTextFile(ENV.FP_CHECKS ?? (get_script_dir() + "checks.ql"));

#! the source of a child Program that calls code of the worker's Program
const CallerSource = "\nhash<auto> sub call(code c) { return c(); }\n";

FastPathProbe obj();
code c = sub () {};

#! returns a trusted child Program with the checks
Program sub child() {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.loadModule("DataProvider");
    p.parse(ChecksSource + CallerSource, "checks");
    return p;
}

#! runs the code in a thread that the worker starts and returns its result
auto sub in_thread(code call) {
    Queue q();
    background sub () {
        try {
            q.push({"rv": call()});
        } catch (hash<ExceptionInfo> ex) {
            q.push({"ex": ex.err + ": " + ex.desc});
        }
    }();
    hash<auto> r = q.get(HangGuard);
    if (r.ex) {
        throw "THREAD-ERROR", r.ex;
    }
    return r.rv;
}

#! the answers of the checks in each context of the process
hash<auto> sub run_all() {
    Program p = child();
    return {
        "main": fp_run_checks(obj, c),
        "thread": in_thread(auto sub () { return fp_run_checks(obj, c); }),
        "child Program": p.callFunction("fp_run_checks", obj, c),
        "child Program in a thread": in_thread(auto sub () { return p.callFunction("fp_run_checks", obj, c); }),
        "called by a child Program": p.callFunction("call", auto sub () { return fp_run_checks(obj, c); }),
        "detached": SandboxManager::callDetached(\fp_run_checks(), (obj, c)),
        "system policy": SandboxManager::callWithSystemPolicy(\fp_run_checks(), (obj, c)),
        "system policy call": SandboxManager::createSystemPolicyCall(\fp_run_checks())(obj, c),
        "bound call": SandboxManager::bindCall(\fp_run_checks())(obj, c),
    };
}

hash<auto> sub counts() {
    return call_function("dbg_sandbox_check_counts");
}

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("skip: the hooks of the fast path exist in a debug build of the library only\n");
    exit(0);
}

hash<auto> start = counts();
printf("seen at start: %y\n", call_function("dbg_sandbox_seen"));
printf("full checks at start: %d\n", start.full);
hash<auto> fast = run_all();
hash<auto> after_fast = counts();
printf("fast path answers: %s\n", after_fast.fast > start.fast ? "some" : "none");
printf("full checks with the fast path: %d\n", after_fast.full - start.full);
call_function("dbg_sandbox_force_full_checks", True);
hash<auto> full = run_all();
call_function("dbg_sandbox_force_full_checks", False);
hash<auto> after_full = counts();
printf("fast path answers when forced off: %d\n", after_full.fast - after_fast.fast);
printf("full checks when forced: %s\n", after_full.full > after_fast.full ? "some" : "none");
foreach string ctx in (keys full) {
    foreach string check in (keys full{ctx}) {
        if (fast{ctx}{check} !== full{ctx}{check}) {
            printf("DIFFERENT: %s: %s: fast %y full %y\n", ctx, check, fast{ctx}{check}, full{ctx}{check});
        }
    }
}
printf("contexts: %d checks: %d\n", full.size(), full.main.size());
# the answers for trusted code, as the full checks give them
printf("main: %y\n", full.main);
printf("seen at end: %y\n", call_function("dbg_sandbox_seen"));
