#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the cases of cancellation-scope-module.qtest: prints "<caller>|<case>|<how>|<answer>|<what the thread did>"

%modern
%no-child-restrictions

%requires ScopeControl
%requires ScopeNoControl

#! the limit of each wait
const Timeout = 30s;

const CallerCode = "
const Timeout = 30s;
code sub own(string how) {
    return string sub (*object scope, *int tid) {
        try {
            return (how == 'scope' ? scope.cancel() : call_function('cancel_thread', tid)) ? 'True' : 'False';
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    };
}
# the caller's code
string sub own_code(string how, object scope, int tid) {
    return call_function(own(how), scope, tid);
}
# the module's own code
string sub module_code(bool declared, string how, bool trusted, bool thread, object scope, int tid) {
    return declared ? ScopeControl::cancel(how, trusted, thread, scope, tid)
        : ScopeNoControl::cancel(how, trusted, thread, scope, tid);
}
# a closure of the caller's that the module calls
string sub callback(bool declared, string how, bool trusted, object scope, int tid) {
    return declared ? ScopeControl::run(trusted, own(how), (scope, tid))
        : ScopeNoControl::run(trusted, own(how), (scope, tid));
}
string sub answer(auto v) { return v ? 'True' : 'False'; }
# a reference of the caller's to the builtin code that the module calls
string sub reference(bool declared, string how, bool trusted, CancellationScope scope, int tid) {
    try {
        code c = how == 'scope' ? \\scope.cancel() : get_cancel();
        list<auto> args = how == 'scope' ? () : (tid,);
        return answer(declared ? ScopeControl::run(trusted, c, args) : ScopeNoControl::run(trusted, c, args));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# a reference of the module's that the caller calls
string sub module_reference(bool declared, string how, CancellationScope scope, int tid) {
    try {
        code c = declared ? ScopeControl::getReference(how, scope) : ScopeNoControl::getReference(how, scope);
        return answer(how == 'scope' ? c() : c(tid));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# the scope of the code's own thread
string sub own_scope() {
    CancellationScope s();
    on_exit s.release();
    s.cancel();
    return s.isRequested() ? 'True' : 'False';
}
# what a thread that the caller sees runs
string sub wait_here(Queue ready, Queue go) {
    ready.push(True);
    string rv = go.get(Timeout);
    usleep(1);
    return rv;
}
# the same, but the code goes on after a request, and returns to the code that called it
string sub catch_here(Queue ready, Queue go) {
    try {
        return wait_here(ready, go);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# loads a module in the caller's code, which sees the thread; with a cancellation point there after the load, as a
# request of sandboxed code applies only to its own code
sub load(string name) { load_module(name); usleep(1); }
";

#! code that may not control threads cannot create a reference to cancel_thread(): it is refused when it is parsed; the
#! closure that it gives instead calls the function by its name
const ReferenceCode = "code sub get_cancel() { return \\cancel_thread(); }";
const NoReferenceCode = "code sub get_cancel() { return create_reference(); } "
    "code sub create_reference() { return bool sub (int tid) { return call_function('cancel_thread', tid); }; }";

string sub host_act(string how, object scope, int tid) {
    try {
        return (how == "scope" ? scope.cancel() : cancel_thread(tid)) ? "True" : "False";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

our code host_trusted = SandboxManager::createTrustedBuildCall(\host_act());

Program sub caller(string name, int po, bool sandbox) {
    Program p(PO_NEW_STYLE | po);
    p.loadModule("ScopeControl");
    p.loadModule("ScopeNoControl");
    string answer = "allowed";
    try {
        Program check(PO_NEW_STYLE | po);
        check.parse(ReferenceCode, "reference");
    } catch (hash<ExceptionInfo> ex) {
        answer = ex.err;
    }
    printf("%s|creates a reference|tid|%s|-\n", name, answer);
    p.parse(CallerCode + (answer == "allowed" ? ReferenceCode : NoReferenceCode), "caller");
    if (sandbox) {
        p.setSandboxManager(new SandboxManager());
    }
    return p;
}

#! Returns the code of an attempt: a function of the caller's
/** The arguments are those of this call: a closure created in a loop would share the loop's variables
*/
code sub attempt_code(Program p, string name, bool declared, *softlist<auto> opts) {
    return string sub (string how, object s, int tid) {
        return p.callFunctionArgs(name, (declared, how) + (opts ?? ()) + (s, tid));
    };
}

#! Makes an attempt against a thread that waits in a scope of its own
/** @param c the attempt; called with the scope and the TID
    @param visible the Program whose code the thread runs while it waits, if any: its code sees the thread
    @param prepare called with the thread's queue before the attempt
    @param func the function of that Program that the thread runs

    @return the attempt's answer and what the thread did
*/
string sub attempt(code c, *Program visible, *code prepare, string func = "wait_here") {
    Queue ready();
    Queue go();
    Queue ended();
    Queue left();
    int tid = background sub () {
        CancellationScope scope();
        ready.push(scope);
        string rv;
        try {
            if (visible) {
                rv = visible.callFunction(func, ready, go);
                left.push(True);
                rv = go.get(Timeout);
            } else {
                ready.push(True);
                rv = go.get(Timeout);
            }
            # a cancellation point after the wait
            usleep(1);
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
        clear_thread_cancel();
        scope.release();
        ended.push(rv);
    }();
    CancellationScope scope = ready.get(Timeout);
    ready.get(Timeout);
    if (prepare) {
        prepare(go, left);
    }
    string rv = c(scope, tid);
    if (prepare) {
        # not run by an attempt that does not take the view; thread_join() below would run it
        # debug-builtin-guard: "prepare" is given only with library debugging (see the callers)
        call_function("dbg_thread_visibility_hook");
    }
    go.push("went on");
    if (visible) {
        go.push("went on");
    }
    string end = ended.get(Timeout);
    remove scope;
    thread_join(tid);
    return rv + "|" + end;
}

{
    # the modules are library modules: a module loaded by a prepended path or by its file has no declared domains
    foreach string mod in ("ScopeControl", "ScopeNoControl") {
        printf("loaded|%s|path|%s|-\n", mod, get_module_hash(){mod}.filename);
    }
}

hash<string, Program> callers = {
    "unrestricted": caller("unrestricted", 0, False),
    "sandbox": caller("sandbox", 0, True),
    "no control": caller("no control", PO_NO_THREAD_CONTROL, False),
    "sandbox without control": caller("sandbox without control", PO_NO_THREAD_CONTROL, True),
};

#! Makes a request against a thread that waits in the init closure of a module that the caller's code loads
/** The closure runs to its end, and the thread is cancelled after it

    @return the answer, what the closure's wait ended with, and what the thread did
*/
string sub attempt_init(Program p, string how, string mod) {
    Queue ready();
    Queue ended();
    # left by a closure whose wait ended before it was released
    ScopeControl::init_go.clear();
    int tid = background sub () {
        CancellationScope scope();
        ready.push(scope);
        string rv = "went on";
        try {
            p.callFunction("load", mod);
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
        clear_thread_cancel();
        scope.release();
        ended.push(rv);
    }();
    CancellationScope scope = ready.get(Timeout);
    ScopeControl::init_entered.get(Timeout);
    string rv = p.callFunction("module_code", True, how, False, False, scope, tid);
    ScopeControl::init_go.push("closure went on");
    rv += "|" + ScopeControl::init_ended.get(Timeout) + ", ";
    rv += ended.get(Timeout);
    remove scope;
    thread_join(tid);
    return rv;
}

int inits = 0;
foreach hash<auto> i in (callers.pairIterator()) {
    Program p = i.value;
    hash<string, code> cases = {
        "own code": string sub (string how, object s, int tid) { return p.callFunction("own_code", how, s, tid); },
        "host's trusted call": string sub (string how, object s, int tid) {
            return call_function(host_trusted, how, s, tid);
        },
    };
    foreach bool declared in ((True, False)) {
        string mod = declared ? "declared" : "undeclared";
        foreach bool trusted in ((True, False)) {
            string label = mod + (trusted ? ", trusted call" : "");
            cases{label + ": module"} = attempt_code(p, "module_code", declared, (trusted, False));
            cases{label + ": module's thread"} = attempt_code(p, "module_code", declared, (trusted, True));
            cases{label + ": callback"} = attempt_code(p, "callback", declared, trusted);
            cases{label + ": caller's reference"} = attempt_code(p, "reference", declared, trusted);
        }
        cases{mod + ": module's reference"} = attempt_code(p, "module_reference", declared);
    }
    foreach hash<auto> c in (cases.pairIterator()) {
        foreach string how in ("tid", "scope") {
            code f = c.value;
            printf("%s|%s|%s|%s\n", i.key, c.key, how,
                attempt(string sub (object s, int tid) { return f(how, s, tid); }));
        }
    }
    # a thread that runs the caller's code, which the caller's code and module code that runs for it see
    foreach string how in ("tid", "scope") {
        code f = string sub (object s, int tid) {
            return p.callFunction("module_code", True, how, False, False, s, tid);
        };
        printf("%s|declared: module, visible thread|%s|%s\n", i.key, how, attempt(f, p));
        # the thread returns from the caller's code, which ended the request's first exception, to the code of another
        # Program, which the scope covers as well
        printf("%s|declared: module, visible thread returns to other code|%s|%s\n", i.key, how,
            attempt(f, p, NOTHING, "catch_here"));
        if (Option::HAVE_LIBRARY_DEBUGGING) {
            # the thread leaves the caller's code after the view was taken and before the request
            printf("%s|declared: module, thread leaves|%s|%s\n", i.key, how, attempt(f, p, sub (Queue go, Queue left) {
                call_function("dbg_thread_visibility_hook", sub () {
                    go.push("left");
                    left.get(Timeout);
                });
            }));
        }
    }
    # a thread in the init closure of a module
    foreach string how in ("tid", "scope") {
        printf("%s|declared: module, thread in an init closure|%s|%s\n", i.key, how,
            attempt_init(p, how, sprintf("ScopeInit%d", ++inits)));
    }
    # a scope whose thread has ended
    {
        Queue q();
        int tid = background sub () { q.push(new CancellationScope()); }();
        CancellationScope s = q.get(Timeout);
        thread_join(tid);
        printf("%s|declared: module, ended thread|scope|%s|-\n", i.key,
            p.callFunction("module_code", True, "scope", False, False, s, tid));
        if (Option::HAVE_LIBRARY_DEBUGGING) {
            # a thread that the caller does not see takes the TID: the scope is not its scope
            Queue go();
            Queue ended();
            call_function("dbg_thread_list_next_tid", tid);
            int other = background sub () {
                string rv;
                try {
                    rv = go.get(Timeout);
                    usleep(1);
                } catch (hash<ExceptionInfo> ex) {
                    rv = ex.err;
                }
                clear_thread_cancel();
                ended.push(rv);
            }();
            string answer = p.callFunction("module_code", True, "scope", False, False, s, tid);
            go.push("went on");
            printf("%s|declared: module, ended thread, TID %s|scope|%s|%s\n", i.key,
                other == tid ? "taken" : "not taken", answer, ended.get(Timeout));
            thread_join(other);
        }
    }
    # the caller's own thread
    printf("%s|own scope|scope|%s|-\n", i.key, p.callFunction("own_scope"));
}
