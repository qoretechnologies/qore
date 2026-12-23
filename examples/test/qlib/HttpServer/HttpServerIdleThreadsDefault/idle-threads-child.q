#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# prints the default idle thread count of an HttpServer (HttpServerIdleThreadsDefault.qtest runs it under taskset)

%modern
%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires HttpServer
%include IdleThreadsServer.qc

printf("%d", idle_threads());
