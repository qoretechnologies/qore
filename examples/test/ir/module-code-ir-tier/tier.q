#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# calls each entry point of TierMod once (module-code-ir-tier.qtest)

%modern
%requires TierMod

int sub script_f(int x) {
    return x + 1;
}

printf("%d %d %d %d %d\n", TierMod::loop_f(3), TierMod::loop_m(3), TierMod::loop_o(3), new TierMod::C().pm(2),
    script_f(1));
