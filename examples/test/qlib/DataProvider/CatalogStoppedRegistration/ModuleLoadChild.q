#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# A stop while the catalog loads the module with the builder of the make-api-call action, or before it loads it, when
# the change is delivered (with the argument "listener"); the child of CatalogStoppedRegistration.qtest

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider
%requires RestClient

%exec-class ModuleLoadChild

class ModuleLoadChild {
    private {
        int lookups = 0;

        #! the lookup that stops its thread: the second one is made while the module is initialized
        int stop_lookup = 2;

        #! the catalog does not keep its listeners
        *StoppingListener listener;

        const Mac = AbstractDataProvider::GenericApiCallActionName;
    }

    constructor() {
        printf("before: %y\n", DataProviderActionCatalog::hasGenericApiCallActionBuilder());
        DataProviderActionCatalog::clearSchemeLookupCallback();
        DataProviderActionCatalog::setSchemeLookupCallback(\lookup());
        if (ARGV[0] == "listener") {
            stop_lookup = 0;
            listener = new StoppingListener("ChildApp", \stop());
            DataProviderActionCatalog::addCatalogChangeListener(listener);
        }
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
        if (++lookups == stop_lookup) {
            stop();
        }
        return {"cls": Class::forName("RestClient::RestConnection")};
    }

    #! Cancels the current thread; the next cancellation point raises the error
    private static stop() {
        int tid = gettid();
        Queue done();
        background sub () { done.push(cancel_thread(tid, "test")); }();
        done.get(60s);
        Mutex m();
        m.lock();
        m.unlock();
    }

    private register(string label, string name) {
        # in a thread of its own, which can be stopped
        Queue q();
        background sub () {
            string rv = "ended";
            on_exit q.push(rv);
            try {
                DataProviderActionCatalog::registerApp(getApp(name));
                rv = "registered";
            } catch (hash<ExceptionInfo> ex) {
                rv = ex.err;
            }
        }();
        printf("%s: %s\n", label, q.get(60s));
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

#! Runs code when an application appears in the catalog
class StoppingListener inherits DataProviderCatalogChangeListener {
    private {
        string app;
        code run;
        bool done;
    }

    constructor(string app, code run) {
        self.app = app;
        self.run = run;
    }

    catalogChanged(int revision) {
        if (!done && DataProviderActionCatalog::getApp(app)) {
            done = True;
            run();
        }
    }
}
