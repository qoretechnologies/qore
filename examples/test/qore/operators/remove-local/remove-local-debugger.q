#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# remove-local.q in a Program that allows a debugger, whose functions keep their locals on the runtime stack and whose
# qcc code has no private root scope (qore#7791); it prints the output of remove-local.q

%allow-debugger
%include ./remove-local.q
