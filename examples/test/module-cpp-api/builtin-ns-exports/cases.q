#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# top-level script %requires of BnsQore, BnsBin, and BnsNone verifying direct use of all 8 declaration kinds exported
# from builtin namespaces (Qore::, Qore::ExpProbeQ::, ExpProbe::, ExpProbe::BuiltinSub::; qore#8708)

%modern
%requires BnsQore
%requires BnsBin
%requires BnsNone

# --- Direct exports from BnsQore (in Qore and Qore::ExpProbeQ) ---
printf("Qore::QK::v(): %d\n", (new Qore::QK()).v());
printf("QK::v(): %d\n", (new QK()).v());
printf("Qore::QC: %d\n", Qore::QC);
printf("Qore::qf(): %d\n", Qore::qf());
printf("Qore::qMixed(string): %s\n", Qore::qMixed("ok"));
hash<Qore::QHd> qhd();
printf("Qore::QHd.a: %d\n", qhd.a);
enum<Qore::QEnum> qe = Qore::QEnum::A;
printf("Qore::QEnum::A: %d\n", qe);
Qore::QInt qi = 17;
printf("Qore::QInt: %d\n", qi);
printf("Qore::qgv: %d\n", Qore::qgv);
printf("Qore::NewQ::K::v(): %d\n", (new Qore::NewQ::K()).v());
printf("Qore::ExpProbeQ::g(): %d\n", Qore::ExpProbeQ::g());
hash<Qore::ExpProbeQ::QProbeHd> qphd();
printf("Qore::ExpProbeQ::QProbeHd.b: %d\n", qphd.b);
printf("Qore::ExpProbeQ::QProbeEnum::P: %d\n", Qore::ExpProbeQ::QProbeEnum::P);

# --- Direct exports from BnsBin (in ExpProbe and ExpProbe::BuiltinSub) ---
printf("ExpProbe::K2::w(): %d\n", (new ExpProbe::K2()).w());
printf("ExpProbe::BC: %d\n", ExpProbe::BC);
printf("ExpProbe::bf(): %d\n", ExpProbe::bf());
hash<ExpProbe::BHd> bhd();
printf("ExpProbe::BHd.x: %d\n", bhd.x);
enum<ExpProbe::BEnum> be = ExpProbe::BEnum::E1;
printf("ExpProbe::BEnum::E1: %d\n", be);
ExpProbe::BInt bi = 37;
printf("ExpProbe::BInt: %d\n", bi);
printf("ExpProbe::bgv: %d\n", ExpProbe::bgv);
printf("ExpProbe::NewNs::K::v(): %d\n", (new ExpProbe::NewNs::K()).v());
printf("ExpProbe::BuiltinSub::userSubF(): %d\n", ExpProbe::BuiltinSub::userSubF());
printf("BnsNone::n(): %d\n", BnsNone::n());
