#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-commit.qtest: under a module parse option mask that strips the restriction
# of external processes, trusted code parses the source of code restricted from external processes, whose constant
# initializer loads a module by its path (ARGV[0]) that runs an external process; prints the result of the load

%modern
%no-child-restrictions

set_module_parse_option_mask(PO_NO_EXTERNAL_PROCESS);

Program restricted(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
restricted.parse(sprintf("%%modern
string sub load() {
    try {
        load_module(%y);
        return 'loaded';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
const L = load();
string sub get_l() { return L; }
", ARGV[0]), "restricted");
printf("%s\n", restricted.callFunction("get_l"));
