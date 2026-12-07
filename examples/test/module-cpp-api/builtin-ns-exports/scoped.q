#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# tests out-of-line scoped declarations directly into builtin namespaces Qore, Qore::ExpProbeQ, and ExpProbe (requires
# no PO_STRONG_ENCAPSULATION, so runs without %modern in source mode; qore#8708)

%new-style
%require-types
%strict-args
%requires BnsScoped

hash<Qore::ScopedHd> sh();
Qore::ScopedInt si = 46;
printf("BnsScoped exports: %d/%d/%d/%d/%d/%d/%d/%d/%d\n", (new Qore::ScopedK()).v(), Qore::SCOPED_C, Qore::scopedFn(),
    sh.s, Qore::ScopedEnum::S1, Qore::scopedGv, si, ExpProbe::scopedBinFn(), Qore::ExpProbeQ::SCOPED_QP_C);
