#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child program of ControllerLateRelease.qtest: ends with a controller that a module holds that is released after
# HttpServerAsyncIo, or starts such a controller while the modules are released

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%append-module-path "${SCRIPT_DIR}"
# loaded first, so it is released last
%requires LateReleaseStore
%requires AsyncSocketIo
%requires HttpServerAsyncIo
%requires LateReleaseController

%exec-class ControllerLateReleaseChild

class ControllerLateReleaseChild {
    constructor() {
        string state = shift ARGV;
        LateReleaseController::set(state == "late");
        if (state == "late") {
            print("end of the program\n");
            return;
        }
        AsyncSocketIoController io();
        HttpAsyncSocketIoController controller(io, new LateReleaseLogger());
        if (state == "started") {
            controller.start();
        }
        LateReleaseStore::set(controller);
        print("end of the program\n");
    }
}
