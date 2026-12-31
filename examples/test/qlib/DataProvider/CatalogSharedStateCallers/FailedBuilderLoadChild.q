#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# A module that a sandboxed caller loads registers a REST application: the catalog loads the module with the builder of
# the make-api-call action on the caller's thread, and undoes its registrations when the load fails; the child of
# CatalogSharedStateCallers.qtest

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%prepend-module-path "${SCRIPT_DIR}/module"
%requires DataProvider
%requires RestClient

%exec-class FailedBuilderLoadChild

class FailedBuilderLoadChild {
    constructor() {
        DataProviderActionCatalog::clearSchemeLookupCallback();
        DataProviderActionCatalog::setSchemeLookupCallback(*hash<auto> sub (string scheme) {
            return scheme == "invented-rest" ? {"cls": Class::forName("RestClient::RestConnection")} : NOTHING;
        });
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        p.parse("nothing sub load() { load_module(\"CatalogRestLoad\"); }", "caller");
        if (ARGV[0] != "host") {
            SandboxManager sm();
            if (ARGV[0] == "uncontrolled") {
                sm.setUncontrolledApiPolicy(True);
            }
            p.setSandboxManager(sm);
        }
        p.callFunction("load");
        printf("app: %y action: %y factory: %y\n", exists DataProviderActionCatalog::getApp("CatalogRestApp"),
            exists DataProviderActionCatalog::getAppAction("CatalogRestApp",
                AbstractDataProvider::GenericApiCallActionName), exists DataProvider::getFactory("m-builder"));
    }
}
