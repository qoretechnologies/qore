#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# replaces and removes a timer callback that holds the last reference to an object whose destructor uses the global
# async I/O controller
# output: one line for each destructor that has ended, and one for each call that set the callback

%modern
%no-child-restrictions

#! Uses the controller in its destructor
class ControllerUser {
    public {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        # each call takes the lock of the controller
        int id = AsyncIoController::addTimerDelay(1h, name);
        bool canceled = AsyncIoController::cancelTimer(id);
        printf("destroyed: %s: %y\n", name, canceled);
    }
}

#! Returns a timer callback with the only reference to a new object
code sub get_callback(string name) {
    ControllerUser user(name);
    return sub (hash<TimerEventInfo> info) {
        printf("%s: %y\n", user.name, info.udata);
    };
}

AsyncIoController::setTimerCallback(get_callback("first"));
printf("set\n");
AsyncIoController::setTimerCallback(get_callback("second"));
printf("replaced\n");

# the callback that was set last is the one that runs
Queue ev();
AsyncIoController::setTimerCallback(sub (hash<TimerEventInfo> info) {
    ev.push(info.udata);
});
printf("replaced again\n");
AsyncIoController::addTimerDelay(0, "fired");
printf("%s\n", ev.get(60s));
