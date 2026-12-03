#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# adds timers with each kind of user data and reports what the timer callback received
# output: one line per timer: "<label>|<udata key set>|<type of udata>|<udata>"
#
# The callback takes the documented hash<TimerEventInfo> type.  Each timer is added after the previous one was
# delivered, so the output does not depend on timing.

%modern
%no-child-restrictions

#! the safety limit for a wait for a timer; the timers fire at once
const Timeout = 60s;

Queue ev();
AsyncIoController::setTimerCallback(sub (hash<TimerEventInfo> info) {
    ev.push(info);
});

#! adds a timer with the given data (or none) and prints what the callback received
sub check(string label, bool with_data, auto udata, bool deadline = False) {
    if (!with_data) {
        AsyncIoController::addTimerDelay(0, NOTHING);
    } else if (deadline) {
        AsyncIoController::addTimer(now_us(), udata);
    } else {
        AsyncIoController::addTimerDelay(0, udata);
    }
    *hash<TimerEventInfo> info = ev.get(Timeout);
    if (!info) {
        printf("%s|timeout\n", label);
        return;
    }
    printf("%s|%s|%s|%y\n", label, info.hasKey("udata") ? "set" : "unset", info.udata.fullType(), info.udata);
}

check("int", True, 42);
check("zero", True, 0);
check("negative", True, -5);
check("float", True, 1.5);
check("true", True, True);
check("false", True, False);
check("number", True, 2.5n);
check("string", True, "s");
check("date", True, 2026-11-28T10:00:00Z);
check("list", True, (1, 2));
check("hash", True, {"a": 1});
check("null", True, NULL);
check("no data", False, NOTHING);
check("int, deadline", True, 7, True);
