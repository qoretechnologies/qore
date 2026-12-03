#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Concurrent calls of closures through their call-reference entries (qore#5578 A2): many threads make the first calls
# of many closures at once (the entries are published on the closures' variants by the first lookup), while other
# threads write the closures' captured variables and read the call stacks of all threads; run under ThreadSanitizer,
# no data race may be reported.
#
# A closure's call reads each captured value under its variable's lock, so every result must be one that the
# closure's code can give with the values that the writer stores: for (v + k) one of v + 1 and v + 3, and for
# (v + k - k), which reads the variable twice, v, v - 2 or v + 2 (the closure's code can see a write between its two
# reads, the call-reference entry reads it once; both are results of the closure's code).  Every closure frame that a
# reader sees must be a user frame of a closure.  A closure that loops until another thread writes its captured
# variable must end.

%modern
%no-child-restrictions

const Threads = 8;
const Rounds = 40;
const Calls = 500;

code<int(int)> sub mk(int k) {
    return int sub (int x) { return x * 3 + k; };
}

int shared = 1;
code<int(int)> reader = int sub (int v) { return v + shared; };
code<int(int)> twice = int sub (int v) { return v + shared - shared; };

int sub call_it(code<int(int)> f, int x) {
    return f(x);
}

int sub call_it0(code<int()> f) {
    return f();
}

Counter running(1);
Counter workers_done(Threads);
Counter others_done(2);
Queue failures();

# the writer of the captured variable
background sub () {
    on_exit others_done.dec();
    int i = 0;
    while (running.getCount()) {
        shared = (++i & 1) ? 3 : 1;
    }
}();

# a reader of the call stacks
background sub () {
    on_exit others_done.dec();
    while (running.getCount()) {
        hash<string, list<hash<CallStackInfo>>> stacks = get_all_thread_call_stacks();
        foreach hash<auto> tid_stack in (stacks.pairIterator()) {
            foreach hash<CallStackInfo> frame in (tid_stack.value) {
                if (frame.function == "<anonymous closure>" && frame.type != "user") {
                    failures.push(sprintf("invalid closure frame: %y", frame));
                }
            }
        }
    }
}();

for (int t = 0; t < Threads; ++t) {
    background sub (int tid) {
        on_exit workers_done.dec();
        for (int r = 0; r < Rounds; ++r) {
            # new closures of the same code each round, called for the first time by every thread at once
            list<code<int(int)>> fl = map mk($1), xrange(16);
            for (int i = 0; i < 16; ++i) {
                int expected = (tid + r) * 3 + i;
                int v = call_it(fl[i], tid + r);
                if (v != expected) {
                    failures.push(sprintf("thread %d round %d closure %d: %d expected %d", tid, r, i, v, expected));
                }
            }
            for (int i = 0; i < Calls; ++i) {
                int v = call_it(reader, i);
                if (v != i + 1 && v != i + 3) {
                    failures.push(sprintf("captured value: %d for %d", v, i));
                    break;
                }
                v = call_it(twice, i);
                if (v != i && v != i - 2 && v != i + 2) {
                    failures.push(sprintf("captured value read twice: %d for %d", v, i));
                    break;
                }
            }
        }
    }(t);
}

workers_done.waitForZero();
running.dec();
others_done.waitForZero();

# a closure that loops until another thread writes its captured variable: it must see the write (its body has a loop,
# so its captured value is not read once when the call is made)
{
    bool done = False;
    code<int()> poller = int sub () {
        int n = 0;
        while (!done) {
            ++n;
        }
        return 1;
    };
    Counter polling(1);
    Queue polled();
    background sub () {
        polling.dec();
        polled.push(call_it0(poller));
    }();
    polling.waitForZero();
    done = True;
    try {
        polled.get(60000);
    } catch (hash<ExceptionInfo> ex) {
        # the polling thread never ends then: the failure is reported and the process ends at once
        printf("the polling closure did not see the write of its captured variable: %s\n", ex.err);
        exit(1);
    }
}
if (failures.size()) {
    list<string> l = ();
    while (failures.size() && l.size() < 10) {
        push l, failures.get();
    }
    printf("%s\n", l.join("\n"));
} else {
    printf("ok\n");
}
