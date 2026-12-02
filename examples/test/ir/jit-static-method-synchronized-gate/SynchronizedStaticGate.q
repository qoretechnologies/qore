#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# a synchronized static method called by native code while another thread holds the gate of its class (qore#5697):
# one of the two threads detects the deadlock

%modern
class C {
    # a synchronized static method whose body only computes: its call waits for the class gate all the same
    synchronized static int ss(int x) {
        return x + 1;
    }
    # holds the class gate while it waits for the mutex that the main thread holds
    synchronized static string hold(Mutex m, Queue entered) {
        entered.push(1);
        try {
            m.lock();
            m.unlock();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
        return "locked";
    }
}
int sub run(int n, Queue go, Queue entered) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        if (i == n - 1) {
            # the other thread holds the class gate when the last call is made
            go.push(1);
            entered.get();
        }
        t = C::ss(t);
    }
    return t;
}
Mutex m();
Queue go();
Queue entered();
Counter done(1);
string other;
m.lock();
background sub () {
    on_exit done.dec();
    go.get();
    other = C::hold(m, entered);
}();
string main;
try {
    main = sprintf("%d", run(5, go, entered));
} catch (hash<ExceptionInfo> ex) {
    main = ex.err;
}
m.unlock();
done.waitForZero();
# the thread that detects the deadlock depends on the order in which the two threads block
if (main == "THREAD-DEADLOCK" || other == "THREAD-DEADLOCK") {
    print("deadlock\n");
} else {
    printf("no deadlock: main: %s other: %s\n", main, other);
}
