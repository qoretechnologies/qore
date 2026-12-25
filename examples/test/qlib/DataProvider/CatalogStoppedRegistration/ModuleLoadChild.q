#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# A stop while the catalog loads the module with the builder of the make-api-call action; the child of
# CatalogStoppedRegistration.qtest

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider
%requires RestClient

%exec-class ModuleLoadChild

class ModuleLoadChild {
    private {
        int lookups = 0;

        const Mac = AbstractDataProvider::GenericApiCallActionName;
    }

    constructor() {
        printf("before: %y\n", DataProviderActionCatalog::hasGenericApiCallActionBuilder());
        DataProviderActionCatalog::clearSchemeLookupCallback();
        DataProviderActionCatalog::setSchemeLookupCallback(\lookup());
        # the second lookup is made while the module is initialized
        register("first", "ChildApp");
        show("ChildApp");
        register("second", "ChildApp");
        show("ChildApp");
        DataProviderActionCatalog::registerApp(getApp("OtherApp"));
        printf("other: %y\n", exists DataProviderActionCatalog::getAppAction("OtherApp", Mac));
    }

    *hash<auto> lookup(string scheme) {
        if (scheme != "invented-rest") {
            return;
        }
        if (++lookups > 1 && lookups <= 1 + ARGV[0].toInt()) {
            throw "THREAD-CANCELLED", "invented";
        }
        return {"cls": Class::forName("RestClient::RestConnection")};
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
