#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child program of ControllerLateRelease.qtest: ends with a controller that a module holds that is released after
# HttpServerAsyncIo, also after an attempt to copy it, or starts such a controller while the modules are released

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
        if (state == "copied") {
            # a copy would take the original's entry for the end of the program with it when it is destroyed
            try {
                controller.copy();
                print("the controller was copied\n");
            } catch (hash<ExceptionInfo> ex) {
                print(ex.err + "\n");
            }
        }
        LateReleaseStore::set(controller);
        print("end of the program\n");
    }
}
