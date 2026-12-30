#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

# for TenantSharedSchemaTypes.qtest: the schema modules are not library code here, so that no scope can be opened for
# the types that a tenant asks for

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider
%requires RestSchemaValidator
%requires OpenApi3
%requires json

const Doc = '{"openapi": "3.0.0", "info": {"title": "t", "version": "1"}, "paths": {}, "components": {"schemas": {
    "Owner": {"type": "object", "properties": {"name": {"type": "string"}}}}}}';

sub main() {
    printf("library: %y\n", get_module_hash().RestSchemaValidator.library);
    OpenApi3Schema doc(Doc, parse_json(Doc));
    DataProvider::freezePublishedObjects(doc);
    SandboxManager sm();
    sm.setIsolationDomain("tenant-a");
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(True);
    Program p(PO_DEFAULT);
    p.setSandboxManager(sm);
    p.parse("%modern\nauto sub call_fn(code f) { return f(); }", "tenant");
    try {
        p.callFunction("call_fn", auto sub () { return doc.getTypeForReference("Owner"); });
        print("no error\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("error: %s\n", ex.err);
    }
}

main();
