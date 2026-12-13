#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

%requires sqlite3
%requires SqlCallbackLib

#! Library code that runs a call reference to Datasource::exec() that code whose sandbox refuses SQL text created runs
#! no SQL text, whatever the form of its call: a direct call, foldl, map, a thread that background starts (qore#9135),
#! nor through call_object_method() with arguments that such code chose; library code that runs SQL of its own still
#! runs it, also after it calls a call reference of such code to a builtin method, which may raise an error (the mark
#! of the builtin's frame does not stay on the thread).  Prints one line for each case:
#! "<borrower>-<kind> <result> <rows>", where the result is "ok" or the error and rows the number of rows in the table
#! afterwards

#! the code of the borrower
const BorrowerCode = "%modern
%requires SqlCallbackLib
const Insert = \"insert into t values (1)\";
string sub result(code c) {
    try {
        c();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
string sub run(string kind, SclRunner r, Datasource ds) {
    switch (kind) {
        case \"own-call-reference\": return result(sub () { code c = \\ds.exec(); c(Insert); });
        case \"library-callback\": return result(sub () { r.callback(\\ds.exec(), Insert); });
        case \"library-foldl\":
            return result(sub () { r.callbackFoldl(\\ds.exec(), \"insert into t values (%v)\", 1); });
        case \"library-map\": return result(sub () { r.callbackMap(\\ds.exec(), Insert); });
        case \"library-background\": return result(sub () { r.callbackBackground(\\ds.exec(), Insert); });
        # library code calls a builtin that the borrower named with arguments that the borrower chose, which calls
        # the method itself
        case \"library-call-object-method\":
            return result(sub () { r.callbackArgs(\\call_object_method(), (ds, \"exec\", Insert)); });
        case \"library-own-sql\": return result(sub () { r.exec(ds, Insert); });
        case \"library-own-sql-after-call-reference\":
            return result(sub () { r.execAfter(ds, Insert, \\ds.getDriverName()); });
        case \"library-own-sql-after-error\": {
            Queue q();
            q.setError(\"TEST-ERROR\", \"the error of the queue\");
            return result(sub () { r.execAfterError(ds, Insert, \\q.get()); });
        }
        case \"library-own-sql-after-bad-args\": {
            # Queue::get() has no variant for a hash
            Queue q();
            return result(sub () { r.execAfterBadArgs(ds, Insert, \\q.get()); });
        }
    }
    throw \"TEST-ERROR\", kind;
}
";

const Kinds = (
    "own-call-reference",
    "library-callback",
    "library-foldl",
    "library-map",
    "library-background",
    "library-call-object-method",
    "library-own-sql",
    "library-own-sql-after-call-reference",
    "library-own-sql-after-error",
    "library-own-sql-after-bad-args",
);

#! a Program of a borrower; with a sandbox unless \a sql_text is NOTHING (the host's own code): a tenant has an
#! isolation domain and may use uncontrolled APIs
Program sub getBorrower(*bool sql_text, bool tenant) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse(BorrowerCode, "borrower");
    if (exists sql_text) {
        SandboxManager sm();
        if (tenant) {
            sm.setUncontrolledApiPolicy(True);
            sm.setIsolationDomain("tenant-a");
        }
        sm.setRawDatasourcePolicy(True);
        sm.setRawSqlAllowed(sql_text);
        p.setSandboxManager(sm);
    }
    return p;
}

sub run_cases() {
    SclRunner runner();
    list<hash<auto>> borrowers = (
        {"name": "host"},
        {"name": "restricted-sql-text-refused", "sql_text": False, "tenant": False},
        {"name": "restricted-sql-text-allowed", "sql_text": True, "tenant": False},
        {"name": "tenant-sql-text-refused", "sql_text": False, "tenant": True},
        {"name": "tenant-sql-text-allowed", "sql_text": True, "tenant": True},
    );
    foreach hash<auto> b in (borrowers) {
        foreach string kind in (Kinds) {
            # a database of its own for each case, with no transaction left open by a thread
            Datasource ds("sqlite3:x@:memory:");
            ds.setAutoCommit(True);
            ds.exec("create table t (id integer)");
            Program p = getBorrower(b.sql_text, b.tenant ?? False);
            if (exists b.sql_text) {
                SandboxManager::transferObjectToProgram(ds, p);
            }
            string rv = p.callFunction("run", kind, runner, ds);
            printf("%s-%s %s %d\n", b.name, kind, rv, runner.count(ds));
        }
    }
}

run_cases();
