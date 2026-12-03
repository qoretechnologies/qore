# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# the probes of the workers of datasource-raw-provider.qtest (qore#8320, qore#8361), included by both workers

#! the probes that each caller runs
const Probes = ("resolve", "own-open", "bound-open", "library-open", "dataprovider-open", "driver-snapshot",
    "path-snapshot", "path-open", "nohost-snapshot", "nohost-open", "tenant-resolve");

#! the probes of a caller restricted from the DATABASE domain, which cannot use the Datasource class itself
const NoDatabaseProbes = ("snapshot", "dataprovider-open");

const ProbeSource = "
string sub probe(string what) {
    try {
        switch (what) {
            case \"resolve\": return get_ds_string(\"raw-provider-ds\") == RawPolicyDsProvider::DsString
                ? \"resolved\" : \"other\";
            # the code creates the datasource from the resolved string: its own choice
            case \"own-open\": {
                Datasource ds(get_ds_string(\"raw-provider-ds\"));
                ds.open();
                ds.close();
                return \"opened\";
            }
            # the code creates the datasource with the snapshot of get_ds_string_ex(): the host's choice (qore#8361)
            case \"bound-open\": {
                hash<DatasourceStringInfo> info = get_ds_string_ex(\"raw-provider-ds\");
                if (info.ds != RawPolicyDsProvider::DsString) {
                    return \"other\";
                }
                if (!info.snapshot) {
                    return \"no-snapshot\";
                }
                Datasource ds = info.snapshot.newDatasource();
                ds.open();
                ds.close();
                return \"opened\";
            }
            # library code creates it for the code, as DataProvider::checkSymbol() does
            case \"library-open\": return RawPolicyDsProvider::open_resolved(\"raw-provider-ds\");
            # the real path: the data provider of the name, which DataProvider::checkSymbol() creates with the snapshot
            # of get_ds_string_ex(); the SqlUtil module of the driver (DbitargetprobeSqlUtil) opens the datasource and
            # raises RAW-PROVIDER-OPENED
            case \"dataprovider-open\": {
                try {
                    DataProvider::tryLoadProviderForConnectionFromEnv(\"raw-provider-ds\");
                    return \"no-open\";
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.desc =~ /RAW-PROVIDER-OPENED/) {
                        return \"opened\";
                    }
                    if (ex.desc =~ /DATASOURCE-ACCESS-DENIED/) {
                        return \"DATASOURCE-ACCESS-DENIED\";
                    }
                    rethrow;
                }
            }
            # a string with a driver is never bound, whatever a provider module returns for it: the module resolves
            # this one
            case \"driver-snapshot\": return snapshot(RawPolicyDsProvider::DriverAlias);
            # a provider module that the environment names by its path is not the host's choice, although it declares
            # host targets
            case \"path-snapshot\": return snapshot(\"path-provider-ds\");
            case \"path-open\": return open_as_library(\"path-provider-ds\");
            # a caller-scoped module that does not declare that its targets are the host's choice (qore#8361)
            case \"nohost-snapshot\": return snapshot(\"nohost-provider-ds\");
            case \"nohost-open\": return open_as_library(\"nohost-provider-ds\");
            # a module that the environment names by its module name that is not library code is never used
            case \"tenant-resolve\": return get_ds_string_ex(\"tenant-provider-ds\").ds;
        }
        return \"unknown probe\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# returns whether get_ds_string_ex() gives a snapshot for the name, which resolves to RawPolicyDsProvider's target
string sub snapshot(string name) {
    hash<DatasourceStringInfo> info = get_ds_string_ex(name);
    if (info.ds != RawPolicyDsProvider::DsString) {
        return \"other\";
    }
    return info.snapshot ? \"snapshot\" : \"none\";
}

# opens the datasource of the name as DataProvider::checkSymbol() creates it: with the snapshot, if any
string sub open_as_library(string name) {
    hash<DatasourceStringInfo> info = get_ds_string_ex(name);
    Datasource ds = info.snapshot ? info.snapshot.newDatasource() : new Datasource(info.ds);
    ds.open();
    ds.close();
    return \"opened\";
}
";

#! the probes of a caller restricted from the DATABASE domain (qore#8320): no snapshot, and library code refuses
#! the datasource that it creates for it
const NoDatabaseSource = "
string sub probe(string what) {
    try {
        switch (what) {
            case \"snapshot\": return get_ds_string_ex(\"raw-provider-ds\").snapshot ? \"snapshot\" : \"none\";
            case \"dataprovider-open\": {
                try {
                    DataProvider::tryLoadProviderForConnectionFromEnv(\"raw-provider-ds\");
                    return \"no-open\";
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.desc =~ /RAW-PROVIDER-OPENED/) {
                        return \"opened\";
                    }
                    if (ex.desc =~ /DATASOURCE-ACCESS-DENIED/) {
                        return \"DATASOURCE-ACCESS-DENIED\";
                    }
                    rethrow;
                }
            }
        }
        return \"unknown probe\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

#! returns a Program for a caller: sandboxed, with the given raw datasource policy, or trusted
Program sub get_caller(*bool sandboxed, *bool raw) {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES, True);
    p.loadModule("dbitargetprobe");
    p.loadModule("DatasourceProvider");
    p.loadModule("RawPolicyDsProvider");
    p.loadModule("DataProvider");
    p.parse(ProbeSource, "raw-provider-probe");
    if (sandboxed) {
        p.setSandboxManager(get_sandbox(raw));
    }
    return p;
}

#! returns a sandbox in which every network and filesystem access is allowed, so that only the raw datasource policy
#! decides
SandboxManager sub get_sandbox(*bool raw) {
    SandboxManager sm();
    sm.setNetworkDefaultPolicy(True);
    sm.setFilesystemDefaultPolicy(True);
    if (raw) {
        sm.setRawDatasourcePolicy(True);
    }
    return sm;
}

#! returns a Program restricted from the DATABASE domain without a sandbox
Program sub get_no_database_caller() {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_NO_DATABASE, True);
    p.loadModule("DatasourceProvider");
    p.loadModule("RawPolicyDsProvider");
    p.loadModule("DataProvider");
    p.parse(NoDatabaseSource, "raw-provider-no-database-probe");
    return p;
}

#! runs the probes of every caller and prints one "<caller>.<probe>=<result>" line for each
sub run_probes() {
    # the module of the name TenantDsProvider is loaded by its path first, so that it is not library code
    load_module(realpath(get_script_dir() + "..") + DirSep + "raw-provider-tenant" + DirSep + "TenantDsProvider.qm");
    hash<string, Program> callers = {
        "trusted": get_caller(),
        "denied": get_caller(True),
        "allowed": get_caller(True, True),
    };
    foreach hash<auto> i in (callers.pairIterator()) {
        foreach string what in (Probes) {
            printf("%s.%s=%s\n", i.key, what, i.value.callFunction("probe", what));
        }
    }
    Program nodb = get_no_database_caller();
    foreach string what in (NoDatabaseProbes) {
        printf("nodb.%s=%s\n", what, nodb.callFunction("probe", what));
    }
}
