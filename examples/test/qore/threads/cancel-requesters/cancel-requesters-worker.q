#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# makes cancellation requests from different requesters (unrestricted code and sandboxed Programs) to a thread and
# reports, for each case, what the thread saw at its next cancellation points in each Program context
# usage: cancel-requesters-worker.q <exec mode>
# output: one line per case: "<case>|<step result>,<step result>,...", where a step result is
# "<where>:<thread_cancelled()>:<reason of the THREAD-CANCELLED raised, '-' without one, or 'none'>"
#
# The requests of a step are made while the thread waits with cancellation deferred, so that all of them are pending
# when the thread reaches its next cancellation point; the thread then reaches it in the Program context of the step
# without passing another one.  Every interleaving is forced with Queues; no case depends on timing.

%modern
%no-child-restrictions

const ExecModes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the safety limit for a wait of the main thread; the cases never reach it
const Timeout = 60s;

#! the code of the sandboxed Programs
const SandboxedSource = "
%modern

bool sub do_cancel(int tid, *string reason) {
    return cancel_thread(tid, reason);
}

# waits with cancellation deferred, then reaches the cancellation points of this Program's code
sub park(code wait, code report, string loc, bool clear) {
    wait();
    if (clear) {
        clear_thread_cancel();
    }
    bool tc = thread_cancelled();
    try {
        for (int i = 0; i < 2; ++i) {
        }
        report(loc, tc);
    } catch (hash<ExceptionInfo> ex) {
        report(loc, tc, ex);
    }
}

# calls code of another Program from this Program's code
sub via(code c) {
    c();
}
";

class CaseRunner {
    public {
        Queue ev();
        Queue go();
        hash<string, Program> pgms;
        code wait;
        code report;
    }

    constructor(ExecMode mode) {
        foreach string name in (("A", "B")) {
            SandboxManager sm();
            Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
            p.setExecMode(mode);
            p.setSandboxManager(sm);
            p.parse(SandboxedSource, "sandboxed-" + name);
            pgms{name} = p;
        }
        # trusted code: the thread waits here with cancellation deferred while the requests of a step are made
        wait = sub () {
            defer_thread_cancel(sub () {
                ev.push("parked");
                go.get();
            });
        };
        # pushes the raw result: the thread can have a request pending, so it must reach no cancellation point here
        # (a regular expression match is one); the main thread formats it
        report = sub (string loc, bool tc, *hash<ExceptionInfo> ex) {
            ev.push({"loc": loc, "tc": tc, "err": ex.err, "desc": ex.desc});
        };
    }

    #! formats the result of a step
    private static string format(hash<auto> r) {
        string result;
        if (!r.err) {
            result = "none";
        } else if (r.err != "THREAD-CANCELLED") {
            result = r.err;
        } else {
            result = (r.desc =~ x/ cancelled: (.*)$/)[0] ?? "-";
        }
        return sprintf("%s:%s:%s", r.loc, r.tc ? "T" : "F", result);
    }

    #! the host's version of the sandboxed Programs' park()
    private parkHost(bool clear) {
        wait();
        if (clear) {
            clear_thread_cancel();
        }
        bool tc = thread_cancelled();
        try {
            for (int i = 0; i < 2; ++i) {
            }
            report("host", tc);
        } catch (hash<ExceptionInfo> ex) {
            report("host", tc, ex);
        }
    }

    #! runs the steps of a case in the target thread; recursive, as a loop statement would be a cancellation point
    private runSteps(list<hash<auto>> steps, int i) {
        if (i == steps.size()) {
            return;
        }
        bool clear = steps[i].clear ?? False;
        switch (steps[i].at) {
            case "host":
                parkHost(clear);
                break;
            case "A":
            case "B":
                pgms{steps[i].at}.callFunction("park", wait, report, steps[i].at, clear);
                break;
            # code of A called from code of B
            case "BA":
                pgms.B.callFunction("via", sub () {
                    pgms.A.callFunction("park", wait, report, "BA", clear);
                });
                break;
        }
        runSteps(steps, i + 1);
    }

    #! makes a request: "host" from this (unrestricted) Program, "A" or "B" from the sandboxed Program
    /** A sandboxed Program's request is delivered only if the thread, which the host started, runs its code where it
        waits (\a at): the thread does not exist for the Program otherwise (qore#6750)
    */
    private request(int tid, string who, *string reason, string at) {
        bool delivered;
        if (who == "host") {
            delivered = cancel_thread(tid, reason);
        } else {
            delivered = pgms{who}.callFunction("do_cancel", tid, reason);
        }
        bool expected = who == "host" || at == who || (at == "BA" && (who == "A" || who == "B"));
        if (delivered != expected) {
            throw "TEST-ERROR", sprintf("the request of %y at %y was %sdelivered", who, at, delivered ? "" : "not ");
        }
    }

    #! runs a case and returns its step results
    string run(list<hash<auto>> steps) {
        int tid = background sub () {
            try {
                runSteps(steps, 0);
            } catch (hash<ExceptionInfo> ex) {
                ev.push(sprintf("escaped:%s:%s", ex.err, ex.desc));
            }
            ev.push("end");
        }();
        list<string> results;
        # the events of the thread after an unexpected one, up to its end
        bool unexpected;
        foreach hash<auto> step in (steps) {
            auto e = ev.get(Timeout);
            if (e != "parked") {
                results += sprintf("unexpected:%y", e);
                unexpected = True;
                break;
            }
            foreach list<auto> req in (step.req ?? ()) {
                request(tid, req[0], req[1], step.at);
            }
            go.push(True);
            e = ev.get(Timeout);
            if (e.typeCode() != NT_HASH) {
                results += sprintf("unexpected:%y", e);
                unexpected = True;
                break;
            }
            results += format(e);
        }
        if (!unexpected) {
            auto e = ev.get(Timeout);
            if (e != "end") {
                results += sprintf("unexpected:%y", e);
            }
        }
        thread_join(tid);
        return results.join(",");
    }
}

#! the cases: each step gives the Program context of the thread, the requests made while it waits, and whether it
#! clears its cancellation first
const Cases = {
    # an unscoped request is delivered wherever the thread is, also after a sandboxed Program's request
    "host,A@host": ({"at": "host", "req": (("host", "h"), ("A", "a"))},),
    "host,A@A": ({"at": "A", "req": (("host", "h"), ("A", "a"))},),
    "A,host@host": ({"at": "host", "req": (("A", "a"), ("host", "h"))},),
    "A,host@A": ({"at": "A", "req": (("A", "a"), ("host", "h"))},),
    "host,A@B": ({"at": "B", "req": (("host", "h"), ("A", "a"))},),
    # requests of two sandboxed Programs: each is delivered in the code it applies to
    "A,B@A": ({"at": "A", "req": (("A", "a"), ("B", "b"))},),
    "A,B@B": ({"at": "B", "req": (("A", "a"), ("B", "b"))},),
    "B,A@A": ({"at": "A", "req": (("B", "b"), ("A", "a"))},),
    "B,A@B": ({"at": "B", "req": (("B", "b"), ("A", "a"))},),
    "A,B@host": ({"at": "host", "req": (("A", "a"), ("B", "b"))},),
    # in code of A called from code of B both apply: the oldest is delivered
    "A,B@BA": ({"at": "BA", "req": (("A", "a"), ("B", "b"))},),
    "B,A@BA": ({"at": "BA", "req": (("B", "b"), ("A", "a"))},),
    # a repeat request of the same requester replaces its reason if it gives one; others do not change it
    "A:a1,B,A:a2@A": ({"at": "A", "req": (("A", "a1"), ("B", "b"), ("A", "a2"))},),
    "A:a1,B,A@A": ({"at": "A", "req": (("A", "a1"), ("B", "b"), ("A",))},),
    "host:h1,A,host@host": ({"at": "host", "req": (("host", "h1"), ("A", "a"), ("host",))},),
    "host:h1,A,host:h2@A": ({"at": "A", "req": (("host", "h1"), ("A", "a"), ("host", "h2"))},),
    "A@A no reason": ({"at": "A", "req": (("A",),)},),
    # the thread switches between Programs: an unscoped request stays pending everywhere until it is cleared, and a
    # clear discards every request
    "switch host,A": (
        {"at": "B", "req": (("host", "h"), ("A", "a"))},
        {"at": "host"},
        {"at": "A"},
        {"at": "host", "clear": True},
        {"at": "A"},
        {"at": "B"},
    ),
    # a scoped request stays pending in the code it applies to and is dropped when evaluated out of scope
    "switch A,B": (
        {"at": "B", "req": (("A", "a"), ("B", "b"))},
        {"at": "B"},
        {"at": "host"},
        {"at": "A"},
    ),
    # a clear in sandboxed code discards only its own Program's request: the unscoped request stays pending and is
    # delivered in code it applies to; a clear in unrestricted code discards every request; a new request is
    # delivered again
    "clear in A": (
        {"at": "A", "req": (("host", "h"), ("B", "b"), ("A", "a")), "clear": True},
        {"at": "B"},
        {"at": "host", "clear": True},
        {"at": "B"},
        {"at": "B", "req": (("B", "b2"),)},
        {"at": "A", "req": (("host", "h2"),)},
    ),
    # a clear in sandboxed code leaves another Program's request pending (code of A called from code of B: both
    # apply)
    "clear in A keeps B": ({"at": "BA", "req": (("A", "a"), ("B", "b")), "clear": True},),
    "clear in A keeps B, B first": ({"at": "BA", "req": (("B", "b"), ("A", "a")), "clear": True},),
    # a clear in unrestricted code discards the requests of every requester
    "host clear": (
        {"at": "host", "req": (("host", "h"), ("A", "a"), ("B", "b")), "clear": True},
        {"at": "A"},
        {"at": "B"},
    ),
    "host clear of scoped requests": (
        {"at": "BA", "req": (("A", "a"), ("B", "b"))},
        {"at": "host", "clear": True},
        {"at": "BA"},
    ),
    # every scoped request that does not apply to the current code is dropped, whatever the order of the requests:
    # the thread then runs code of A without passing a cancellation point outside A and B
    "A,B@B then A": ({"at": "B", "req": (("A", "a"), ("B", "b"))}, {"at": "A"}),
    "B,A@B then A": ({"at": "B", "req": (("B", "b"), ("A", "a"))}, {"at": "A"}),
};

ExecMode mode = ExecModes{ARGV[0] ?? "tiered"};
CaseRunner runner(mode);
foreach hash<auto> i in (Cases.pairIterator()) {
    printf("%s|%s\n", i.key, runner.run(i.value));
}
