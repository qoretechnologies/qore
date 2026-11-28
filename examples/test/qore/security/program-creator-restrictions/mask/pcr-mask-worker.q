#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of program-creator-restrictions-aot.qtest: code restricted from external information and external
# processes loads a module by its path (ARGV[0], source or compiled with qcc) and a library module (PcrMaskedLib, from
# a trusted module directory) under a module parse option mask that strips the restriction of external information;
# prints the effective options of the modules' Programs, what their code may call at run time, and whether code that
# reads external information parses in the Programs that they create when they are initialized and when the
# restricted code calls them

%modern
%no-child-restrictions

# the modules may read external information: the restriction of their loader is stripped from them
set_module_parse_option_mask(PO_NO_EXTERNAL_INFO);

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | PO_NO_EXTERNAL_PROCESS);
r.parse("%modern
hash<auto> sub run(string path) {
    load_module(path);
    load_module('PcrMaskedLib');
    hash<auto> rv = {};
    foreach string m in (('PcrMasked', 'PcrMaskedLib')) {
        rv{m + '-options'} = call_function(m + '::module_options');
        rv{m + '-restrictions'} = call_function(m + '::module_restrictions');
        rv{m + '-runtime-external-info'} = call_function(m + '::runtime_call', 'gethostname');
        rv{m + '-runtime-external-process'} = call_function(m + '::runtime_call', 'backquote', 'true');
        rv{m + '-init'} = call_function(m + '::get_init_result');
        rv{m + '-call'} = call_function(m + '::compile_now');
    }
    return rv;
}
", "restricted");
hash<auto> rv = r.callFunction("run", ARGV[0]);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("%s=%s\n", i.key, i.value);
}
