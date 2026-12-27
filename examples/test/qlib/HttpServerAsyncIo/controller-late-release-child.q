#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child program of ControllerLateRelease.qtest: ends with a controller that a module holds that is released after
# HttpServerAsyncIo

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%append-module-path "${SCRIPT_DIR}"
# loaded first, so it is released last
%requires LateReleaseStore
%requires AsyncSocketIo
%requires HttpServerAsyncIo

%exec-class ControllerLateReleaseChild

class ControllerLateReleaseChild {
    constructor() {
        AsyncSocketIoController io();
        HttpAsyncSocketIoController controller(io, new LateReleaseLogger());
        if ((shift ARGV) == "started") {
            controller.start();
        }
        LateReleaseStore::set(controller);
        print("end of the program\n");
    }
}
