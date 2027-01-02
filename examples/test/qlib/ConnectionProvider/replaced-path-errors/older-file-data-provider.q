#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by ReplacedPathErrors.qtest: gets the data provider of a file connection whose directory has a variable, with a
# FileDataProvider module that cannot hide the directory, which is in TEST_DIR; prints a line for each caller

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires ConnectionProvider

load_module(ENV.TEST_DIR + "/FileDataProvider");

our FilesystemConnection c = new FilesystemConnection({
    "name": "c",
    "display_name": "c",
    "short_desc": "c",
    "desc": "c",
    "url": "file://" + ENV.TEST_DIR + "/$TEST_NAME",
});
# the host permits the reference for the code that the connection is lent to
c.allowEnvReferences();

#! prints the class of the data provider or the error
sub report(string caller, code get) {
    try {
        printf("%s: %s\n", caller, get());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", caller, ex.err, ex.desc);
    }
}

report("host", string sub () { return c.getDataProvider().className(); });
Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
SandboxManager sm();
sm.setFilesystemDefaultPolicy(True);
sm.setUncontrolledApiPolicy(False);
p.setSandboxManager(sm);
p.parse("string sub run(object c) { return c.getDataProvider().className(); }", "tenant");
report("sandbox", string sub () { return p.callFunction("run", c); });
