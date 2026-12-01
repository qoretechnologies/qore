#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# calls a function of FallbackMod that cannot be lowered to IR twice and one that can once (module-code-ir-tier.qtest)

%modern
%requires FallbackMod

printf("%d %d %d\n", FallbackMod::mixed(1), FallbackMod::mixed(2), FallbackMod::plain(1));
