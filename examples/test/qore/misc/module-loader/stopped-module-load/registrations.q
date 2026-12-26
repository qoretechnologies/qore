# -*- mode: qore; indent-tabs-mode: nil -*-
# one case of stopped-module-load.qtest: registrations.q <case> [<argument>]

# Copyright 2026 Qore Technologies, s.r.o.

%modern

%no-child-restrictions
%requires DataProvider
%requires StopLoadSync

our string what = ARGV[0];
our *string arg = ARGV[1];

#! loads a module and returns the exception that the load raises, if any
string sub load(string mod) {
    try {
        load_module(mod);
        return "loaded";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! loads a module as the DataProvider module does: the registrations are rolled back if the load fails
string sub load_registrations(string mod) {
    int sp = ImplicitModuleTransaction::savepoint();
    try {
        load_module(mod);
        for (int i = 0; i < 2; ++i) {
        }
        ImplicitModuleTransaction::commit(sp);
        return "loaded";
    } catch (hash<ExceptionInfo> ex) {
        string rv = ex.err;
        try {
            ImplicitModuleTransaction::rollback(sp);
        } catch (hash<ExceptionInfo> ex1) {
            rv += " and rollback " + ex1.err;
        }
        return rv;
    }
}

#! prints which factories are registered
sub show_factories() {
    hash<string, bool> h = map {$1: True}, DataProvider::DataProvider::listFactories() ?? ();
    printf("factories: dependency %y, outer %y\n", h.StopLoadDependency ?? False, h.StopLoadOuter ?? False);
}

#! runs code in a new thread, which can be stopped, and returns the result
string sub in_thread(code<string()> f) {
    Queue q();
    background sub () {
        string rv = f();
        clear_thread_cancel();
        q.push(rv);
    }();
    return q.get();
}

#! stops the thread at the first change of the catalog
class StopListener inherits DataProviderCatalogChangeListener {
    public {
        int calls;
    }

    catalogChanged(int revision) {
        if (!calls++) {
            Sync::stop();
        }
    }
}

switch (what) {
    # registrations of a module and of the module that it requires
    case "registrations":
        Sync::work = arg;
        printf("first: %s\n", in_thread(string sub () { return load_registrations("StopLoadOuter"); }));
        printf("later: %s, %s\n", load("StopLoadOuter"), load("StopLoadDependency"));
        printf("ended: dependency %d, outer %d\n", Sync::ended.StopLoadDependency ?? 0,
            Sync::ended.StopLoadOuter ?? 0);
        show_factories();
        break;

    # the first load of a module of Qore that is loaded on demand is stopped at its first registration
    case "on-demand": {
        StopListener listener();
        printf("first: %s\n", in_thread(string sub () {
            int id = DataProviderActionCatalog::addCatalogChangeListener(listener);
            on_exit {
                clear_thread_cancel();
                DataProviderActionCatalog::removeCatalogChangeListener(id);
            }
            return load_registrations("RestClientDataProvider");
        }));
        printf("called: %y\n", listener.calls > 0);
        printf("later: %s\n", load("RestClientDataProvider"));
        printf("factory: %y\n", exists DataProvider::DataProvider::getFactory("restclient"));
        break;
    }
}
