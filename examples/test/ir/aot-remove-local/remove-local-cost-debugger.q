#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# remove-local-cost.q in a Program that allows a debugger, whose functions keep their locals on the runtime stack
# (qore#7791): the native code removes them there with qore_rt_remove_local(_aot)(); see aot-remove-local.qtest

%allow-debugger
%include ./remove-local-cost.q
