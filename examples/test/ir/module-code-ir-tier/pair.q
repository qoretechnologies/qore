#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# two threads make the first calls of a function of TierMod at the same time (module-code-ir-tier.qtest): with
# QORE_IR_TEST_LAZY_LOWER_PAIR=pair_f, the lowering of the function on its first call waits until both calls have
# entered it

%modern
%requires TierMod

sub call(Queue results, int x) {
    results.push(TierMod::pair_f(x));
}

Queue results();
background call(results, 1);
background call(results, 2);
# bounded, so that a call that fails ends the run instead of blocking it
list<int> l = (results.get(60s), results.get(60s));
printf("%y\n", sort(l));
