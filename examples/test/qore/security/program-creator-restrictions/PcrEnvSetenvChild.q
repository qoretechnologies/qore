#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-modules.qtest, run with this directory in the module path
#
# ARGV[0] "setenv": run with QORE_DATA_PROVIDERS=PcrDpReg and no other provider variables; the variables of the three
# provider loaders are set to the names of library modules that the process did not start with (PcrDpLate, PcrCpLate,
# PcrDsLate) before any provider module is loaded, by this Program's own setup code (code restricted from external
# information cannot change the environment since qore#8013); this Program then loads the provider modules, which are
# initialized only now, and restricted code has each loader look a name up (code restricted from external information
# cannot load the provider modules itself).  Prints whether the modules
# were loaded, whether the module that the process started with was loaded, and whether the host's own data provider
# lookup loads the module that the variable names now (the host reads the environment as it is)
#
# ARGV[0] "nonlib": run with QORE_CONNECTION_PROVIDERS, QORE_DATASOURCE_PROVIDERS and QORE_DATA_PROVIDERS set to
# PcrCpRuntime, a module found only in a directory that this Program adds to the module path (not library code);
# restricted code has each loader look a name up; prints whether the module was loaded

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../program-creator-restrictions-runtime"

if (ARGV[0] == "setenv") {
    # the environment changes after the process started: the loaders take the names from the environment that it
    # started with
    setenv("QORE_DATA_PROVIDERS", "PcrDpLate");
    setenv("QORE_CONNECTION_PROVIDERS", "PcrCpLate");
    setenv("QORE_DATASOURCE_PROVIDERS", "PcrDsLate");
}

# the provider modules are initialized only now
load_module("DataProvider");
load_module("ConnectionProvider");
load_module("DatasourceProvider");

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
r.parse("%modern
%requires DataProvider
%requires ConnectionProvider
%requires DatasourceProvider
nothing sub lookup() {
    try {
        DataProvider::getFactory('pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
    try {
        # live-provider-optin: a lookup of a name that no provider defines, to have the loader load its modules
        get_connection('pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
    try {
        get_ds_string('pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
}
", "restricted");
r.callFunction("lookup");

if (ARGV[0] == "setenv") {
    printf("data provider: %y\n", exists get_module_hash().PcrDpLate);
    printf("connection provider: %y\n", exists get_module_hash().PcrCpLate);
    printf("datasource provider: %y\n", exists get_module_hash().PcrDsLate);
    printf("configured: %y\n", exists get_module_hash().PcrDpReg);
    Program h(PO_NEW_STYLE);
    h.parse("%modern
%requires DataProvider
nothing sub lookup() {
    try {
        DataProvider::getFactory('pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
}
", "host");
    h.callFunction("lookup");
    printf("host: %y\n", exists get_module_hash().PcrDpLate);
} else {
    printf("non-library: %y\n", exists get_module_hash().PcrCpRuntime);
}
