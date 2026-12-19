# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The child of DataProviderSandboxFactoryLoad.qtest's moduleLoadRoutesRefusedTest() (qore#9062): every public route
# of the DataProvider, ProviderIndexUtil and ConnectionProvider modules that loads a module for its caller is called
# by sandboxed code of every kind, and the modules loaded by each call are recorded; then trusted code makes the same
# calls as a control.  The test appends this file to the parse directives and sandboxHarnessHelper()

# the sandboxed code also looks connection schemes and LLM provider factories up
sbx_mods += ("ConnectionProvider", "QoreLlmTypes");

#! the sandbox kinds
const Kinds = (
    "default",
    "uncontrolled",
    "code-safety",
    "sandbox+po-no-proc",
    "sandbox+po-no-modules",
    "system-policy-cap",
    "call-with-system-policy",
    "sandbox-provenance",
    "background-thread",
);

#! the probes: "code" for sandboxed code, "dyn" instead of it for code restricted from PROCESS_CONTROL (which may not
#! parse a direct call of a PROCESS_CONTROL method), and "cap" for the host's closure that a capability runs
list<hash<auto>> probes = (
    # qore#9062 B1: one public call loaded any module for a sandbox
    {
        "name": "tryLoadModule",
        "code": "return ProviderIndexUtil::tryLoadModule('SbxLoadFixtureMod');",
        "dyn": "return call_static_method('ProviderIndexUtil::ProviderIndexUtil', 'tryLoadModule', "
            "'SbxLoadFixtureMod');",
        "cap": auto sub () { return ProviderIndexUtil::tryLoadModule("SbxLoadFixtureMod"); },
    },
    # B1: the bulk load of every factory module
    {
        "name": "tryLoadModule-bulk",
        "code": "hash<string, int> rv = {'loaded': 0, 'refused': 0, 'other': 0}; "
            "foreach string m in (DataProvider::FactoryModuleList) { "
            "try { ++rv{ProviderIndexUtil::tryLoadModule(m) ? 'loaded' : 'other'}; } "
            "catch (hash<ExceptionInfo> ex) { "
            "++rv{ex.err == 'PROVIDER-INDEX-REGISTRATION-DENIED' ? 'refused' : 'other'}; } } return rv;",
        "dyn": "hash<string, int> rv = {'loaded': 0, 'refused': 0, 'other': 0}; "
            "foreach string m in (DataProvider::FactoryModuleList) { "
            "try { ++rv{call_static_method('ProviderIndexUtil::ProviderIndexUtil', 'tryLoadModule', m) "
            "? 'loaded' : 'other'}; } "
            "catch (hash<ExceptionInfo> ex) { "
            "++rv{ex.err == 'INVALID-FUNCTION-ACCESS' ? 'refused' : 'other'}; } } return rv;",
        "cap": auto sub () {
            hash<string, int> rv = {"loaded": 0, "refused": 0, "other": 0};
            foreach string m in (DataProvider::FactoryModuleList) {
                try {
                    ++rv{ProviderIndexUtil::tryLoadModule(m) ? "loaded" : "other"};
                } catch (hash<ExceptionInfo> ex) {
                    ++rv{ex.err == "PROVIDER-INDEX-REGISTRATION-DENIED" ? "refused" : "other"};
                }
            }
            return rv;
        },
    },
    # qore#9062 B2: lookups of an app or scheme that is not loaded load the modules that the index names
    {
        "name": "checkAppModule",
        "code": "return ProviderIndexUtil::checkAppModule('SbxIdxApp');",
        "cap": auto sub () { return ProviderIndexUtil::checkAppModule("SbxIdxApp"); },
    },
    {
        "name": "checkSchemeModule",
        "code": "return ProviderIndexUtil::checkSchemeModule('sbxscheme');",
        "cap": auto sub () { return ProviderIndexUtil::checkSchemeModule("sbxscheme"); },
    },
    {
        "name": "getScheme",
        "code": "return ConnectionSchemeCache::getScheme('sbxscheme');",
        "cap": auto sub () { return ConnectionSchemeCache::getScheme("sbxscheme"); },
    },
    # qore#9062 B3: a lookup of a scheme of ConnectionSchemeCache::SchemeMap loaded its module, and getLoadAll()
    # loaded the module of every scheme of the map
    {
        "name": "getScheme-map",
        "code": "return exists ConnectionSchemeCache::getScheme('github');",
        "cap": auto sub () { return exists ConnectionSchemeCache::getScheme("github"); },
    },
    {
        "name": "getSchemeEx-map",
        "code": "return exists ConnectionSchemeCache::getSchemeEx('github');",
        "cap": auto sub () { return exists ConnectionSchemeCache::getSchemeEx("github"); },
    },
    {
        "name": "getSchemeEx-indexed",
        "code": "return exists ConnectionSchemeCache::getSchemeEx('sbxscheme');",
        "cap": auto sub () { return exists ConnectionSchemeCache::getSchemeEx("sbxscheme"); },
    },
    {
        "name": "getDefaultOptionValues-map",
        "code": "return ConnectionSchemeCache::getDefaultOptionValues('github');",
        "cap": auto sub () { return ConnectionSchemeCache::getDefaultOptionValues("github"); },
    },
    {
        "name": "getLoadAll",
        "code": "hash<auto> h = ConnectionSchemeCache::getLoadAll(); "
            "return {'github': h.hasKey('github'), 'http': h.hasKey('http')};",
        "cap": auto sub () {
            hash<auto> h = ConnectionSchemeCache::getLoadAll();
            return {"github": h.hasKey("github"), "http": h.hasKey("http")};
        },
    },
    # B3: a scheme lookup loaded the module of an LLM provider that LlmProviderRegistry refuses to load
    {
        "name": "getScheme-then-llm",
        "code": "ConnectionSchemeCache::getScheme('anthropic'); return LlmProviderRegistry::getFactory('anthropic');",
        "cap": auto sub () {
            ConnectionSchemeCache::getScheme("anthropic");
            return LlmProviderRegistry::getFactory("anthropic");
        },
    },
    {
        "name": "getLoadAll-then-llm",
        "code": "ConnectionSchemeCache::getLoadAll(); return LlmProviderRegistry::getFactory('anthropic');",
        "cap": auto sub () {
            ConnectionSchemeCache::getLoadAll();
            return LlmProviderRegistry::getFactory("anthropic");
        },
    },
    # B2: the action getters answer from the index
    {
        "name": "getActionHash",
        "code": "return (keys DataProviderActionCatalog::getActionHash('SbxIdxApp')) ?? ();",
        "cap": auto sub () { return (keys DataProviderActionCatalog::getActionHash("SbxIdxApp")) ?? (); },
    },
    {
        "name": "getActionHashEx",
        "code": "return keys DataProviderActionCatalog::getActionHashEx('SbxIdxApp');",
        "cap": auto sub () { return keys DataProviderActionCatalog::getActionHashEx("SbxIdxApp"); },
    },
    {
        "name": "getActions",
        "code": "return (map $1.action, DataProviderActionCatalog::getActions('SbxIdxApp')) ?? ();",
        "cap": auto sub () { return (map $1.action, DataProviderActionCatalog::getActions("SbxIdxApp")) ?? (); },
    },
    {
        "name": "getActionsEx",
        "code": "return map $1.action, DataProviderActionCatalog::getActionsEx('SbxIdxApp');",
        "cap": auto sub () { return map $1.action, DataProviderActionCatalog::getActionsEx("SbxIdxApp"); },
    },
    {
        "name": "getAppAction",
        "code": "*hash<DataProviderActionInfo> a = DataProviderActionCatalog::getAppAction('SbxIdxApp', 'run'); "
            "return a ? {'desc': a.desc, 'opt_type': a.options.limit.type.getName()} : NOTHING;",
        "cap": auto sub () {
            *hash<DataProviderActionInfo> a = DataProviderActionCatalog::getAppAction("SbxIdxApp", "run");
            return a ? {"desc": a.desc, "opt_type": a.options.limit.type.getName()} : NOTHING;
        },
    },
    {
        "name": "getAppActionEx",
        "code": "hash<DataProviderActionInfo> a = DataProviderActionCatalog::getAppActionEx('SbxIdxApp', 'run'); "
            "return {'desc': a.desc, 'opt_type': a.options.limit.type.getName()};",
        "cap": auto sub () {
            hash<DataProviderActionInfo> a = DataProviderActionCatalog::getAppActionEx("SbxIdxApp", "run");
            return {"desc": a.desc, "opt_type": a.options.limit.type.getName()};
        },
    },
    {
        "name": "getAppActionEx-missing",
        "code": "return DataProviderActionCatalog::getAppActionEx('SbxIdxApp', 'nope').action;",
        "cap": auto sub () { return DataProviderActionCatalog::getAppActionEx("SbxIdxApp", "nope").action; },
    },
    {
        "name": "searchAppActionSubstr",
        "code": "return (map $1.action, DataProviderActionCatalog::searchAppActionSubstr('SbxIdxApp', "
            "'ACTION DESC')) ?? ();",
        "cap": auto sub () {
            return (map $1.action, DataProviderActionCatalog::searchAppActionSubstr("SbxIdxApp", "ACTION DESC"))
                ?? ();
        },
    },
    {
        "name": "searchAppActionSubstr-case",
        "code": "return (map $1.action, DataProviderActionCatalog::searchAppActionSubstr('SbxIdxApp', "
            "'ACTION DESC', False)) ?? ();",
        "cap": auto sub () {
            return (map $1.action, DataProviderActionCatalog::searchAppActionSubstr("SbxIdxApp", "ACTION DESC",
                False)) ?? ();
        },
    },
    {
        "name": "searchAppActionRegex",
        "code": "return (map $1.action, DataProviderActionCatalog::searchAppActionRegex('SbxIdxApp', "
            "'^run action$')) ?? ();",
        "cap": auto sub () {
            return (map $1.action, DataProviderActionCatalog::searchAppActionRegex("SbxIdxApp", "^run action$"))
                ?? ();
        },
    },
    {
        "name": "searchAppActionSubstrEx",
        "code": "return (map $1.action, DataProviderActionCatalog::searchAppActionSubstrEx('SbxIdxApp', "
            "'description')) ?? ();",
        "cap": auto sub () {
            return (map $1.action, DataProviderActionCatalog::searchAppActionSubstrEx("SbxIdxApp",
                "description")) ?? ();
        },
    },
    {
        "name": "searchAppActionRegexEx",
        "code": "return (map $1.action, DataProviderActionCatalog::searchAppActionRegexEx('SbxIdxApp', "
            "'nomatch')) ?? ();",
        "cap": auto sub () {
            return (map $1.action, DataProviderActionCatalog::searchAppActionRegexEx("SbxIdxApp", "nomatch"))
                ?? ();
        },
    },
    # B2: the enumeration of the indexed apps with an action lookup of each
    {
        "name": "getActionHash-bulk",
        "code": "int n = 0; foreach hash<auto> app in (ProviderIndexUtil::getCachedApps()) { "
            "n += DataProviderActionCatalog::getActionHash(app.name).size(); } return n;",
        "cap": auto sub () {
            int n = 0;
            foreach hash<auto> app in (ProviderIndexUtil::getCachedApps()) {
                n += DataProviderActionCatalog::getActionHash(app.name).size();
            }
            return n;
        },
    },
    # B2: the provider of an action of an app that is not loaded
    {
        "name": "dpForAction",
        "code": "return DataProviderActionCatalog::getDataProviderForAction("
            "DataProviderActionCatalog::getAppActionEx('SbxIdxApp', 'run'));",
        "cap": auto sub () {
            return DataProviderActionCatalog::getDataProviderForAction(
                DataProviderActionCatalog::getAppActionEx("SbxIdxApp", "run"));
        },
    },
    # qore#9062 S1: the environment's modules were loaded for a sandbox through the sibling APIs
    {
        "name": "envReport",
        "code": "return DataProvider::loadProvidersFromEnvironmentWithReport().size();",
        "cap": auto sub () { return DataProvider::loadProvidersFromEnvironmentWithReport().size(); },
    },
    {
        "name": "envConnection",
        "code": "return DataProvider::tryLoadProviderForConnectionFromEnv('sbx-9062-none');",
        "cap": auto sub () { return DataProvider::tryLoadProviderForConnectionFromEnv("sbx-9062-none"); },
    },
    # qore#9062 S2: a type of a known type module loaded the module
    {
        "name": "getType",
        "code": "return DataProvider::getType('qore/ftp/event');",
        "cap": auto sub () { return DataProvider::getType("qore/ftp/event"); },
    },
    {
        "name": "getTypeEx",
        "code": "return DataProvider::getTypeEx('qore/ftp/event');",
        "cap": auto sub () { return DataProvider::getTypeEx("qore/ftp/event"); },
    },
    # a type that no type module provides is unknown, as before
    {
        "name": "getType-unknown",
        "code": "return DataProvider::getType('qore/no-such-9062/type');",
        "cap": auto sub () { return DataProvider::getType("qore/no-such-9062/type"); },
    },
);

list<hash<auto>> rows = ();
foreach string kind in (Kinds) {
    foreach hash<auto> probe in (probes) {
        list<string> before = sort(keys get_module_hash());
        string code_str = (kind == "sandbox+po-no-proc" && probe.dyn) ? probe.dyn : probe.code;
        hash<auto> res = invokeInSandbox(kind, code_str, probe.cap);
        list<string> after = sort(keys get_module_hash());
        rows += {
            "kind": kind,
            "probe": probe.name,
            "new_mods": (map $1, after, !inlist($1, before)) ?? (),
            "res": res,
        };
    }
}

hash<auto> controls;
# the trusted lookups load the modules that the index names, if there is an index
{
    bool before_app = get_module_hash().hasKey("SbxIdxFixtureMod");
    bool before_scheme = get_module_hash().hasKey("SbxSchemeFixtureMod");
    controls.checkSchemeModule = {
        "before": before_scheme,
        "rv": ProviderIndexUtil::checkSchemeModule("sbxscheme"),
        "after": get_module_hash().hasKey("SbxSchemeFixtureMod"),
    };
    controls.getActionHash = {
        "before": before_app,
        "rv": (keys DataProviderActionCatalog::getActionHash("SbxIdxApp")) ?? (),
    };
}

# trusted code loads the modules of the environment, as before qore#9062
{
    bool before = get_module_hash().hasKey("SbxEnvFixtureMod");
    *AbstractDataProvider dp = DataProvider::tryLoadProviderForConnectionFromEnv("sbx-9062-none");
    controls.envConnection = {
        "before": before,
        "rv": dp ? dp.getName() : NOTHING,
        "after": get_module_hash().hasKey("SbxEnvFixtureMod"),
    };
}

# trusted code loads the type module, as before qore#9062
{
    bool before = get_module_hash().hasKey("FtpPollerUtil");
    *AbstractDataProviderType t = DataProvider::getType("qore/ftp/event");
    controls.getType = {
        "before": before,
        "rv": t ? t.getName() : NOTHING,
        "after": get_module_hash().hasKey("FtpPollerUtil"),
    };
}

# trusted code loads the modules of the schemes of ConnectionSchemeCache::SchemeMap, as before qore#9062
{
    bool before = get_module_hash().hasKey("GitHubRestClient");
    *hash<auto> info = ConnectionSchemeCache::getScheme("github");
    controls.getScheme = {
        "before": before,
        "rv": exists info,
        "after": get_module_hash().hasKey("GitHubRestClient"),
    };
}
{
    bool before = get_module_hash().hasKey("AnthropicRestClient");
    ConnectionSchemeCache::getScheme("anthropic");
    *AbstractLlmProviderFactory factory = LlmProviderRegistry::getFactory("anthropic");
    controls.schemeThenLlm = {
        "before": before,
        "rv": factory ? factory.className() : NOTHING,
        "after": get_module_hash().hasKey("AnthropicRestClient"),
    };
}
# the sandboxed getLoadAll() calls did not mark the registry as fully loaded: trusted code still loads the modules of
# the map (in one mode only, as it loads every module of the map)
if (ENV.SBX_9062_LOAD_ALL_CONTROL) {
    bool before = get_module_hash().hasKey("AftershipRestClient");
    hash<auto> all = ConnectionSchemeCache::getLoadAll();
    controls.getLoadAll = {
        "before": before,
        "rv": all.hasKey("aftership"),
        "after": get_module_hash().hasKey("AftershipRestClient"),
    };
}

# the controls: trusted code loads the module on demand, as before qore#9062
{
    bool before = get_module_hash().hasKey("SbxLoadFixtureMod");
    bool loaded = ProviderIndexUtil::tryLoadModule("SbxLoadFixtureMod");
    controls.tryLoadModule = {
        "before": before,
        "rv": loaded,
        "after": get_module_hash().hasKey("SbxLoadFixtureMod"),
    };
}

printf("%s\n", make_json({"rows": rows, "factory_modules": DataProvider::FactoryModuleList.size(),
    "controls": controls}));
