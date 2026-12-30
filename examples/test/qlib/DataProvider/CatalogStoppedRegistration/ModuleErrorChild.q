#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# An error in the initialization of the module with the builder of the make-api-call action; the child of
# CatalogStoppedRegistration.qtest

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
# an invented module with the name of the module with the builder
%prepend-module-path "${SCRIPT_DIR}/module"
%requires DataProvider
%requires RestClient

%exec-class ModuleErrorChild

class ModuleErrorChild {
    private {
        const Mac = AbstractDataProvider::GenericApiCallActionName;
    }

    constructor() {
        DataProviderActionCatalog::clearSchemeLookupCallback();
        DataProviderActionCatalog::setSchemeLookupCallback(\lookup());
        register("first", "ChildApp");
        show("ChildApp");
        register("second", "ChildApp");
        show("ChildApp");
    }

    *hash<auto> lookup(string scheme) {
        return scheme == "invented-rest" ? {"cls": Class::forName("RestClient::RestConnection")} : NOTHING;
    }

    private register(string label, string name) {
        try {
            DataProviderActionCatalog::registerApp(getApp(name));
            printf("%s: registered\n", label);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", label, ex.err);
        }
    }

    private show(string name) {
        printf("app: %y action: %y builder: %y\n", exists DataProviderActionCatalog::getApp(name),
            exists DataProviderActionCatalog::getAppAction(name, Mac),
            DataProviderActionCatalog::hasGenericApiCallActionBuilder());
    }

    private static hash<DataProviderAppInfo> getApp(string name) {
        return <DataProviderAppInfo>{
            "name": name,
            "display_name": name,
            "short_desc": "an invented application",
            "desc": "an invented application",
            "groups": (AppGroup::DataTransformation,),
            "scheme": "invented-rest",
            "logo": "<svg/>",
            "logo_file_name": "invented.svg",
            "logo_mime_type": "image/svg+xml",
            "dynamic": True,
        };
    }
}
