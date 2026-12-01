#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# calls a function of FallbackMod that cannot be lowered to IR and one that can (module-code-ir-tier.qtest)

%modern
%requires FallbackMod

printf("%d %d\n", FallbackMod::mixed(1), FallbackMod::plain(1));
