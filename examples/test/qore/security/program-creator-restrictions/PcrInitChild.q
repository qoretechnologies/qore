#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions.qtest, run with this directory in QORE_MODULE_DIR so that PcrInit is library
# code: code restricted from external information loads PcrInit, whose initialization creates a Program for itself;
# prints the result of the compilation in that Program, and of one made when the restricted code calls the module

%modern
%no-child-restrictions

# the module itself may read external information: its loader's restriction is stripped from it
set_module_parse_option_mask(PO_NO_EXTERNAL_INFO);

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
r.parse("%modern
%requires PcrInit
*string sub load() { return PcrInit::get_init_result(); }
string sub call() { return PcrInit::compile_now(); }
*string sub load_kept() { return PcrInit::get_kept_result(); }
string sub call_kept() { return PcrInit::compile_kept_now(); }
", "restricted");
printf("init: %s\n", r.callFunction("load"));
printf("call: %s\n", r.callFunction("call"));
# with the kept Program if called with an argument (program-creator-restrictions-parse.qtest)
if (ARGV[0]) {
    printf("init-kept: %s\n", r.callFunction("load_kept"));
    printf("call-kept: %s\n", r.callFunction("call_kept"));
}
