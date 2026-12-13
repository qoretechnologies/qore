#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

%prepend-module-path "${SCRIPT_DIR}/lib"
%prepend-module-path "${SCRIPT_DIR}"
%requires FsUtil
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

#! the code of a parse-option-restricted borrower without a sandbox: uses no network, filesystem, or thread helpers
#! so every single-domain parse option can parse and exercise checkSecretAccess() directly (qore#9224)
const PoBorrowerCode = "%modern
%requires SecretAccessLib
string sub run(code c) {
    try {
        return c() == \"THE-SECRET\" ? \"ok\" : \"wrong\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == \"PERMISSION-DENIED\" && ex.desc =~ /cannot take the/ ? ex.err : ex.err + \": \" + ex.desc;
    }
}
string sub direct(SalHolder h) {
    return run(string sub () { return h.getSecret(); });
}
string sub callObject(SalHolder h) {
    return run(string sub () { return call_object_method(h, \"getSecret\"); });
}
string sub provider(SalProvider p, SalHolder h) {
    return run(string sub () { return p.use(h); });
}
string sub ownHolder() {
    return run(string sub () { SalHolder h(); return h.getSecret(); });
}
";

Program sub getPoBorrower(int po) {
    Program p(PO_NO_CHILD_PO_RESTRICTIONS | po);
    p.parse(PoBorrowerCode, "po-borrower");
    return p;
}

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

    # parse-option-restricted non-sandboxed callers (qore#9224):
    # - PO_NO_EXTERNAL_INFO non-owner is refused across direct, call_object_method, path-module, async, thread-pool,
    #   and timer routes (owner and library code still allowed)
    # - trusted sandboxes (setUncontrolledApiPolicy(True), no isolation domain, with and without QSEL_CODE_SAFETY)
    #   are refused as non-owners (qore#9224)
    # - other single-domain restrictions without PO_NO_EXTERNAL_INFO are NOT refused
    TmpDir ptmp("qore-secret-access-path-");
    foreach hash<auto> tcfg in ((
        {"pfx": "trusted-sbx-", "code_safety": False, "mod": "SecretAccessPathTS", "cls": "SapTsUser"},
        {"pfx": "trusted-sbx-code-safety-", "code_safety": True, "mod": "SecretAccessPathTSCS", "cls": "SapTscsUser"},
    )) {
        Program tp(PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager tsm();
        tsm.setUncontrolledApiPolicy(True);
        if (tcfg.code_safety) {
            tsm.setEnforcementLevel(QSEL_CODE_SAFETY);
        }
        tsm.addFilesystemAllowedPath(path: ptmp.path, access_modes: QSEC_READ);
        tp.setSandboxManager(tsm);
        tp.parse(BorrowerCode, tcfg.pfx + "borrower");
        report(tcfg.pfx + "direct", tp.callFunction("direct", holder));
        report(tcfg.pfx + "call-object-method", tp.callFunction("callObject", holder));
        report(tcfg.pfx + "provider", tp.callFunction("provider", provider, holder));
        report(tcfg.pfx + "own-holder", tp.callFunction("ownHolder"));
        string mpath = ptmp.path + DirSep + tcfg.mod + ".qm";
        {
            File mf();
            mf.open2(mpath, O_CREAT | O_WRONLY | O_TRUNC);
            mf.write(sprintf("%%modern\nmodule %s { version = \"1.0\"; desc = \"t\"; author = \"t\";\n"
                "    url = \"t\"; license = \"MIT\"; }\n%%requires SecretAccessLib\n"
                "public class %s { string use(SalHolder h) { return h.getSecret(); } }\n",
                tcfg.mod, tcfg.cls));
        }
        Program tpm(PO_NO_CHILD_PO_RESTRICTIONS);
        tpm.setSandboxManager(tsm);
        tpm.parse(sprintf(PathModuleCode, mpath, tcfg.cls), tcfg.pfx + "path");
        report(tcfg.pfx + "path-module", tpm.callFunction("viaPathModule", holder));
    }
    {
        # Grant case (qore#9224): a host closure called by a sandboxed borrower on a holder owned by another host
        # Program -- plain closure is refused (with checkSecretAccess() text), whereas a host system-policy
        # capability (createSystemPolicyCall) is allowed by grant-aware qore_caller_may_receive_host_secrets()
        Program other_host(PO_NO_CHILD_PO_RESTRICTIONS);
        other_host.parse("%modern\n%requires SecretAccessLib\nSalHolder sub makeHolder() { return new SalHolder(); }\n",
            "other-host");
        SalHolder other_holder = other_host.callFunction("makeHolder");
        code plain_cb = string sub (SalHolder h) {
            try {
                return h.getSecret() == "THE-SECRET" ? "ok" : "wrong";
            } catch (hash<ExceptionInfo> ex) {
                return ex.err == "PERMISSION-DENIED" && ex.desc =~ /cannot take the secret/
                    ? ex.err
                    : ex.err + ": " + ex.desc;
            }
        };
        code grant_cb = SandboxManager::createSystemPolicyCall(string sub (SalHolder h) {
            try {
                return h.getSecret() == "THE-SECRET" ? "ok" : "wrong";
            } catch (hash<ExceptionInfo> ex) {
                return ex.err == "PERMISSION-DENIED" && ex.desc =~ /cannot take the secret/
                    ? ex.err
                    : ex.err + ": " + ex.desc;
            }
        });
        Program gp = getBorrower("%modern\n%requires SecretAccessLib\n"
            "string sub callCb(code cb, SalHolder h) { return cb(h); }\n");
        report("sandboxed-host-closure-plain", gp.callFunction("callCb", plain_cb, other_holder));
        report("sandboxed-host-closure-grant", gp.callFunction("callCb", grant_cb, other_holder));
    }
    {
        Program p(PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
        p.parse(BorrowerCode, "po-no-external-info");
        report("po-no-external-info-direct", p.callFunction("direct", holder));
        report("po-no-external-info-call-object-method", p.callFunction("callObject", holder));
        report("po-no-external-info-provider", p.callFunction("provider", provider, holder));
        report("po-no-external-info-provider-twice", p.callFunction("providerTwice", provider, holder));
        report("po-no-external-info-call-async", p.callFunction("callAsync", holder));
        report("po-no-external-info-thread-pool", p.callFunction("threadPool", holder));
        report("po-no-external-info-timer", p.callFunction("timer", holder));
        report("po-no-external-info-own-holder", p.callFunction("ownHolder"));
        string po_mpath = ptmp.path + DirSep + "SecretAccessPathPO.qm";
        {
            File mf();
            mf.open2(po_mpath, O_CREAT | O_WRONLY | O_TRUNC);
            mf.write("%modern\nmodule SecretAccessPathPO { version = \"1.0\"; desc = \"t\"; author = \"t\";\n"
                "    url = \"t\"; license = \"MIT\"; }\n%requires SecretAccessLib\n"
                "public class SapPoUser { string use(SalHolder h) { return h.getSecret(); } }\n");
        }
        Program pm(PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
        pm.parse(sprintf(PathModuleCode, po_mpath, "SapPoUser"),
            "po-no-external-info-path");
        report("po-no-external-info-path-module", pm.callFunction("viaPathModule", holder));
    }
    foreach hash<auto> cfg in ((
        {"name": "po-no-network-direct", "po": PO_NO_NETWORK},
        {"name": "po-no-filesystem-direct", "po": PO_NO_FILESYSTEM},
        {"name": "po-no-database-direct", "po": PO_NO_DATABASE},
        {"name": "po-no-thread-control-direct", "po": PO_NO_THREAD_CONTROL},
        {"name": "po-no-process-control-direct", "po": PO_NO_PROCESS_CONTROL},
        {"name": "po-no-global-vars-direct", "po": PO_NO_GLOBAL_VARS},
    )) {
        Program p = getPoBorrower(cfg.po);
        report(cfg.name, p.callFunction("direct", holder));
    }
}

run_cases();
