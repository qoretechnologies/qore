#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-modules.qtest, run with QORE_DATA_PROVIDERS=PcrDpReg and this directory in
# the module path: restricted code sets the variables of the provider loaders to the paths of modules of its own and
# has the loaders look a name up; prints whether its modules were loaded, and whether the module name that the process
# configured is loaded (ARGV[0] is this directory)

%modern
%no-child-restrictions
# loaded first by this unrestricted code, when QORE_DATA_PROVIDERS names PcrDpReg
%requires DataProvider

# the modules of the restricted code, outside the module path
string dir = ARGV[0] + DirSep + ".." + DirSep + "program-creator-restrictions-tenant" + DirSep;

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
r.parse("%modern
%requires DataProvider
nothing sub dp(string v) {
    setenv('QORE_DATA_PROVIDERS', v);
    DataProvider::getFactory('pcr-none');
}
nothing sub cp(string v) {
    setenv('QORE_CONNECTION_PROVIDERS', v);
    load_module('ConnectionProvider');
    try {
        call_function('ConnectionProvider::get_connection', 'pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
}
nothing sub ds(string v) {
    setenv('QORE_DATASOURCE_PROVIDERS', v);
    load_module('DatasourceProvider');
    try {
        call_function('DatasourceProvider::get_ds_string', 'pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
}
", "restricted");

r.callFunction("dp", dir + "PcrDpEvil.qm");
printf("data provider path: %y\n", exists get_module_hash().PcrDpEvil);
r.callFunction("dp", "PcrDpReg");
printf("data provider name: %y\n", exists get_module_hash().PcrDpReg);
r.callFunction("cp", dir + "PcrCpEvil.qm");
printf("connection provider path: %y\n", exists get_module_hash().PcrCpEvil);
r.callFunction("ds", dir + "PcrDsEvil.qm");
printf("datasource provider path: %y\n", exists get_module_hash().PcrDsEvil);
