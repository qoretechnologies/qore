#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-modules.qtest, run with this directory in the module path, so that
# PcrRegistry and PcrInitCb are library code: code restricted from external information gives PcrRegistry a callback
# and loads PcrInitCb, whose initialization creates a Program for itself and calls the callback, which has PcrRegistry
# create one; prints the result of the compilation in each

%modern
%no-child-restrictions
# loaded first by this unrestricted code
%requires PcrRegistry

# the modules themselves may read external information: the restriction of their loader is stripped from them
set_module_parse_option_mask(PO_NO_EXTERNAL_INFO);

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
r.parse("%modern
%requires PcrRegistry
string sub run() {
    PcrRegistry::set(string sub () { return PcrRegistry::compile(); });
    load_module('PcrInitCb');
    return sprintf('own: %s\ncallback: %s', call_function('PcrInitCb::get_own'),
        call_function('PcrInitCb::get_callback'));
}
", "restricted");
printf("%s\n", r.callFunction("run"));
