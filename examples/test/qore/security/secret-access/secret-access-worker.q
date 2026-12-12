#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/lib"
%prepend-module-path "${SCRIPT_DIR}"
%requires SecretAccessLib

#! The checks of SandboxManager::checkSecretAccess() (qore#7863): prints one line for each case, "<case> <result>",
#! where the result is "ok" if the call gave the secret, or the error of the exception; the test runs it in each
#! execution mode and as a program compiled with qcc

#! the code of the borrower
const BorrowerCode = "%modern
%requires SecretAccessLib
%requires Mapper
string sub run(code c) {
    try {
        return c() == \"THE-SECRET\" ? \"ok\" : \"wrong\";
    } catch (hash<ExceptionInfo> ex) {
        # the refusal of the check has its own text: not a refusal of something else on the way
        return ex.err == \"PERMISSION-DENIED\" && ex.desc =~ /cannot take the/ ? ex.err : ex.err + \": \" + ex.desc;
    }
}
string sub direct(SalHolder h) {
    return run(string sub () { return h.getSecret(); });
}
string sub provider(SalProvider p, SalHolder h) {
    return run(string sub () { return p.use(h); });
}
string sub providerTwice(SalProvider p, SalHolder h) {
    return run(string sub () { return p.useTwice(h); });
}
string sub providerByName(SalProvider p, SalHolder h) {
    return run(string sub () { return p.useByName(h); });
}
string sub callObject(SalHolder h) {
    return run(string sub () { return call_object_method(h, \"getSecret\"); });
}
string sub callRef(SalHolder h) {
    code c = \\h.getSecret();
    return run(c);
}
#! builtins that run a call reference of the borrower's: the code that called them is the borrower (qore#9172)
string sub callFunction(SalHolder h) {
    return run(string sub () { return call_function(\\h.getSecret()); });
}
string sub callFunctionArgs(SalHolder h) {
    return run(string sub () { return call_function_args(\\h.getSecret(), ()); });
}
string sub withCallContext(SalHolder h) {
    return run(string sub () { return with_call_context(get_call_context(), \\h.getSecret()); });
}
string sub mapRef(SalHolder h) {
    code c = \\h.getSecret();
    return run(string sub () { return (map c(), 1)[0]; });
}
#! builtins that start a thread for a call reference of the borrower's: the method call has no call site on the
#! thread, so no library code acts for the borrower (qore#9172)
string sub callAsync(SalHolder h) {
    return run(string sub () { return call_async(\\h.getSecret()).get(); });
}
string sub parallelMap(SalHolder h) {
    return run(string sub () { return parallel_map(\\h.getSecretFor(), (1,))[0]; });
}
string sub threadPool(SalHolder h) {
    ThreadPool tp(1);
    on_exit tp.stopWait();
    tp.submit(\\h.takeSecret());
    string r = h.waitTaken();
    return r == \"THE-SECRET\" ? \"ok\" : r;
}
string sub timer(SalHolder h) {
    AsyncIoController::addTimerDelay(1ms, \\h.takeSecret());
    string r = h.waitTaken();
    return r == \"THE-SECRET\" ? \"ok\" : r;
}
string sub providerByCallFunction(SalProvider p, SalHolder h) {
    return run(string sub () { return p.useByCallFunction(h); });
}
#! library code calls a method call reference that the borrower created (a callback): the borrower's call
#! (qore#9172)
string sub callbackRef(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callback(\\h.getSecret()); });
}
string sub callbackRefByCallFunction(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callbackByCallFunction(\\h.getSecret()); });
}
string sub mapperCode(SalHolder h) {
    return run(string sub () {
        Mapper m({\"out\": {\"code\": \\h.getSecretFor()}});
        return m.mapData({\"a\": 1}).out;
    });
}
string sub callbackUntyped(SalProvider p, SalHolder h) {
    auto x = h;
    return run(string sub () { return p.callback(\\x.getSecret()); });
}
string sub callbackStatic(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callbackWith(\\SalHolder::getSecretOf(), h); });
}
#! library code calls a method call reference that the borrower created, and the method first calls a call reference
#! of the borrower to a builtin method: the frame of the builtin is marked as well, and when it returns, the mark of
#! the method's frame is back (qore#9135)
string sub callbackRefAfterBuiltin(SalProvider p, SalHolder h) {
    Queue q();
    return run(string sub () { return p.callbackWith(\\h.getSecretAfter(), \\q.size()); });
}
#! library code calls the method itself, which calls a call reference of the borrower to a builtin method first: the
#! mark of the builtin's frame does not stay on the thread (qore#9135)
string sub providerAfterBuiltin(SalProvider p, SalHolder h) {
    Queue q();
    return run(string sub () { return p.useAfter(h, \\q.size()); });
}
#! library code calls a method call reference that the borrower created, and the method calls a call reference of the
#! borrower to a builtin method with an argument that none of its variants takes, which fails before the builtin's
#! frame is entered, catches the error and then makes the check: the mark of the method's frame is not restored from
#! a frame that was not marked (qore#9135)
string sub callbackRefAfterBadArgs(SalProvider p, SalHolder h) {
    Queue q();
    string r = run(string sub () { return p.callbackWith(\\h.getSecretAfterError(), \\q.get()); });
    # the call of the builtin failed with the error of its arguments (no variant of Queue::get() takes a hash)
    return r + \" \" + h.getLastError();
}
string sub callbackCallFunctionArgs(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callbackByCallFunctionArgs(\\h.getSecretFor(), (1,)); });
}
string sub callbackAsync(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callbackAsync(\\h.getSecret()); });
}
#! a reference that builtin code makes in the library's Program for the borrower is not one that library code made:
#! getCallReference() run by a thread that call_async() started for the borrower, or called by library code through
#! the borrower's reference
string sub launderCallAsync(SalProvider p, SalHolder h) {
    return run(string sub () {
        code lc = call_async(\\h.getCallReference(), \"getSecret\").get();
        return p.callback(lc);
    });
}
string sub launderLibrary(SalProvider p, SalHolder h) {
    return run(string sub () {
        code lc = p.callbackWith(\\h.getCallReference(), \"getSecret\");
        return p.callback(lc);
    });
}
#! a function of the module that makes the check itself, called by the borrower directly and through references that
#! builtin code made in the module's Program for the borrower
string sub functionDirect(SalProvider p, SalHolder h) {
    return run(string sub () { return sal_get_secret(h); });
}
string sub functionLaunderCallAsync(SalProvider p, SalHolder h) {
    return run(string sub () {
        code lf = call_async(\\h.getCallReference(), \"sal_get_secret\").get();
        return lf(h);
    });
}
string sub functionLaunderLibrary(SalProvider p, SalHolder h) {
    return run(string sub () {
        code lf = p.callbackWith(\\h.getCallReference(), \"sal_get_secret\");
        return lf(h);
    });
}
string sub providerFunction(SalProvider p, SalHolder h) {
    return run(string sub () { return p.useFunction(h); });
}
#! a method of the module that acts for its caller, reached as a callback of the module: the module acts for its caller
string sub providerOwnCallbackViaCallback(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callbackWith(\\p.useByOwnCallback(), h); });
}
string sub providerOwnCallback(SalProvider p, SalHolder h) {
    return run(string sub () { return p.useByOwnCallback(h); });
}
string sub callback(SalProvider p, SalHolder h) {
    return run(string sub () { return p.callback(string sub () { return h.getSecret(); }); });
}
string sub ownHolder() {
    return run(string sub () { SalHolder h(); return h.getSecret(); });
}
#! the code of another tenant calls the method: two isolation domains govern the code together
string sub viaOtherTenant(Program other, SalHolder h) {
    return other.callFunction(\"direct\", h);
}
";

const PathModuleCode = "%modern
%requires SecretAccessLib
%requires %s
string sub run(code c) {
    try {
        return c() == \"THE-SECRET\" ? \"ok\" : \"wrong\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == \"PERMISSION-DENIED\" && ex.desc =~ /cannot take the/ ? ex.err : ex.err + \": \" + ex.desc;
    }
}
string sub viaPathModule(SalHolder h) {
    return run(string sub () { return new %s().use(h); });
}
";

#! a Program that a sandbox restricts; tenant: it has an isolation domain and may use uncontrolled APIs
#! po: more parse options (PO_BROKEN_RANGE: its call_function() calls are forwarded as the calls of legacy code)
Program sub getBorrower(string code, bool tenant = False, string domain = "tenant-a", int po = 0) {
    Program p(PO_NO_CHILD_PO_RESTRICTIONS | po);
    SandboxManager sm();
    if (tenant) {
        sm.setUncontrolledApiPolicy(True);
        sm.setIsolationDomain(domain);
    }
    # the borrower may read the module that it loads by its path
    sm.addFilesystemAllowedPath(path: get_script_dir(), access_modes: QSEC_READ);
    p.setSandboxManager(sm);
    p.parse(code, "borrower");
    return p;
}

sub report(string name, string result) {
    printf("%s %s\n", name, result);
}

sub run_cases() {
    SalHolder holder();
    SalProvider provider();

    # the host (the owner, not restricted)
    string host;
    try {
        host = holder.getSecret() == "THE-SECRET" ? "ok" : "wrong";
    } catch (hash<ExceptionInfo> ex) {
        host = ex.err;
    }
    report("host", host);

    foreach bool tenant in (False, True) {
        string pfx = tenant ? "tenant-" : "restricted-";
        Program p = getBorrower(BorrowerCode, tenant);
        report(pfx + "direct", p.callFunction("direct", holder));
        report(pfx + "provider", p.callFunction("provider", provider, holder));
        report(pfx + "provider-twice", p.callFunction("providerTwice", provider, holder));
        report(pfx + "provider-by-name", p.callFunction("providerByName", provider, holder));
        report(pfx + "call-object-method", p.callFunction("callObject", holder));
        report(pfx + "call-ref", p.callFunction("callRef", holder));
        report(pfx + "callback", p.callFunction("callback", provider, holder));
        report(pfx + "callback-ref", p.callFunction("callbackRef", provider, holder));
        report(pfx + "callback-ref-by-call-function", p.callFunction("callbackRefByCallFunction", provider, holder));
        # (a tenant cannot set up a Mapper: it changes the options of a type that every Program shares)
        if (!tenant) {
            report(pfx + "mapper-code", p.callFunction("mapperCode", holder));
        }
        report(pfx + "callback-untyped", p.callFunction("callbackUntyped", provider, holder));
        report(pfx + "callback-static", p.callFunction("callbackStatic", provider, holder));
        report(pfx + "callback-ref-after-builtin", p.callFunction("callbackRefAfterBuiltin", provider, holder));
        report(pfx + "provider-after-builtin", p.callFunction("providerAfterBuiltin", provider, holder));
        report(pfx + "callback-ref-after-bad-args", p.callFunction("callbackRefAfterBadArgs", provider, holder));
        report(pfx + "callback-call-function-args", p.callFunction("callbackCallFunctionArgs", provider, holder));
        report(pfx + "callback-async", p.callFunction("callbackAsync", provider, holder));
        report(pfx + "launder-call-async", p.callFunction("launderCallAsync", provider, holder));
        report(pfx + "launder-library", p.callFunction("launderLibrary", provider, holder));
        report(pfx + "function-direct", p.callFunction("functionDirect", provider, holder));
        report(pfx + "function-launder-call-async", p.callFunction("functionLaunderCallAsync", provider, holder));
        report(pfx + "function-launder-library", p.callFunction("functionLaunderLibrary", provider, holder));
        report(pfx + "provider-function", p.callFunction("providerFunction", provider, holder));
        report(pfx + "provider-own-callback-via-callback", p.callFunction("providerOwnCallbackViaCallback", provider,
            holder));
        report(pfx + "provider-own-callback", p.callFunction("providerOwnCallback", provider, holder));
        report(pfx + "call-function", p.callFunction("callFunction", holder));
        report(pfx + "call-function-args", p.callFunction("callFunctionArgs", holder));
        report(pfx + "with-call-context", p.callFunction("withCallContext", holder));
        report(pfx + "map-ref", p.callFunction("mapRef", holder));
        report(pfx + "provider-by-call-function", p.callFunction("providerByCallFunction", provider, holder));
        report(pfx + "call-async", p.callFunction("callAsync", holder));
        report(pfx + "parallel-map", p.callFunction("parallelMap", holder));
        report(pfx + "thread-pool", p.callFunction("threadPool", holder));
        report(pfx + "timer", p.callFunction("timer", holder));
        Program lp = getBorrower(BorrowerCode, tenant, "tenant-a", PO_BROKEN_RANGE);
        report(pfx + "legacy-call-function", lp.callFunction("callFunction", holder));
        report(pfx + "legacy-call-function-args", lp.callFunction("callFunctionArgs", holder));
        report(pfx + "own-holder", p.callFunction("ownHolder"));
        string mod = tenant ? "SecretAccessPathT" : "SecretAccessPath";
        if (tenant) {
            # the code of one tenant calls the code of another one, which calls the method: it belongs to no tenant,
            # and is refused (a mixed isolation domain counts as a tenant, as it fails closed)
            Program other = getBorrower(BorrowerCode, True, "tenant-b");
            report("mixed-tenants-direct", p.callFunction("viaOtherTenant", other, holder));
        }
        Program pm = getBorrower(sprintf(PathModuleCode, get_script_dir() + "/" + mod + ".qm",
            tenant ? "SaptUser" : "SapUser"), tenant);
        report(pfx + "path-module", pm.callFunction("viaPathModule", holder));
    }
}

run_cases();
