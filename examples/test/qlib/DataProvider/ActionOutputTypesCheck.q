#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# Worker script for ActionOutputTypes-1..4.qtest.
#
# Usage: ActionOutputTypesCheck.q MODULE...
#
# Prints one line of JSON for each application registered by the given modules, comparing each action's registered
# output_type against the type reported by the data provider at action.path (getResponseTypeWithOptions(),
# getRecordType(), or getEventTypes()) by type name and field names, inside a network-denied sandbox (no network calls,
# no login).

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"
%requires DataProvider
%requires ConnectionProvider
%requires json
%requires RestSchemaActions
%requires reflection

%exec-class ActionOutputTypesCheck

class ActionOutputTypesPlantedProvider inherits AbstractDataProvider {
    public {
        static HashDataType ActualResponseType = ActionOutputTypesPlantedProvider::makeActualType();
    }

    static HashDataType makeActualType() {
        HashDataType t("PlantedActualResponse");
        t.addField(new QoreDataField("choice", "single choice", StringType));
        return t;
    }

    string getName() {
        return "planted";
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return <DataProviderInfo>{
            "name": "planted",
            "supports_request": True,
        };
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return ActualResponseType;
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return {"choice": "ok"};
    }
}

class ActionOutputTypesCheck {
    public {
        const CredentialOptions = (
            ("aws_keyid", "aws_secret", "aws_region"),
            ("token", "apikey", "api_key"),
            ("oauth2_client_id", "oauth2_client_secret"),
        );

        const NoServer = "127.0.0.1:1";
        const NoValue = "/no-such-directory/no-such-file";

        const Hosts = {
            "assemblyai": "api.assemblyai.com",
            "bfl": "api.bfl.ai",
        };

        const Logins = {
            "imap": "test:test@",
        };

        const HostOptions = {
            "platform_url": True,
        };
    }

    private {
        Program locked;
    }

    constructor() {
        SandboxManager sandbox();
        sandbox.setEnforcementLevel(QSEL_CODE_SAFETY);
        sandbox.setFilesystemDefaultPolicy(True);
        sandbox.setUncontrolledApiPolicy(True);
        sandbox.setNetworkDefaultPolicy(False);
        locked = new Program(PO_NEW_STYLE);
        locked.setSandboxManager(sandbox);

        # verify network denial is active
        try {
            SandboxManager::callGoverned(\ActionOutputTypesCheck::connectTest(), locked);
            throw "CHECK-ERROR", "the network lock does not work";
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "NETWORK-ACCESS-DENIED") {
                rethrow;
            }
        }

        DataProviderWebhook::registerWebhookApis(
            hash<auto> sub (hash<auto> config) { return {"url": "https://hooks.example.invalid/1", "ctx": 1}; },
            sub (hash<auto> info) {}
        );

        if (ARGV.size() == 1 && ARGV[0] == "--planted") {
            runPlantedCheck();
            return;
        }

        hash<string, bool> done = map {$1.name: True}, DataProviderActionCatalog::getAllApps() ?? ();
        load_module("RestClientDataProvider");
        hash<string, string> app_mod = {};
        foreach string mod in (ARGV) {
            load_module(mod);
            foreach hash<DataProviderAppInfo> app in (DataProviderActionCatalog::getAllApps() ?? ()) {
                if (!done{app.name} && !app_mod{app.name}) {
                    app_mod{app.name} = mod;
                }
            }
        }
        foreach hash<DataProviderAppInfo> app in (DataProviderActionCatalog::getAllApps() ?? ()) {
            if (!done{app.name}) {
                done{app.name} = True;
                checkApp(app_mod{app.name} ?? "", app);
            }
        }
    }

    private static connectTest() {
        Socket sock();
        sock.connect(NoServer, 1s);
    }

    private runPlantedCheck() {
        HashDataType wrong_type("PlantedWrongResponse");
        wrong_type.addField(new QoreDataField("choices", "wrong list field", StringType));
        ActionOutputTypesPlantedProvider prov();
        list<hash<DataProviderActionInfo>> acts = (
            <DataProviderActionInfo>{
                "app": "__ActionOutputTypesPlantedTest",
                "action": "ok-action",
                "display_name": "OK action",
                "short_desc": "Matches provider",
                "desc": "Matches provider",
                "path": "/planted",
                "action_code": DPAT_API,
                "output_type": ActionOutputTypesPlantedProvider::ActualResponseType,
            },
            <DataProviderActionInfo>{
                "app": "__ActionOutputTypesPlantedTest",
                "action": "bad-action",
                "display_name": "Bad action",
                "short_desc": "Wrong output type",
                "desc": "Wrong output type",
                "path": "/planted",
                "action_code": DPAT_API,
                "output_type": wrong_type,
            },
        );
        list<hash<auto>> results = ();
        foreach hash<DataProviderActionInfo> act in (acts) {
            hash<auto> row = {} + {
                "app": act.app,
                "action": act.action,
                "reg_type": act.output_type.getName(),
                "reg_class": act.output_type.className(),
            };
            row += compareActionWithProvider(act, prov);
            push results, row;
        }
        printf("%s\n", make_json({
            "app": "__ActionOutputTypesPlantedTest",
            "results": results,
        }));
    }

    private checkApp(string mod, hash<DataProviderAppInfo> app) {
        list<string> credentials = ();
        if (app.scheme) {
            credentials = SandboxManager::callGoverned(\ActionOutputTypesCheck::findCredentials(), locked,
                app.scheme);
        }
        list<hash<auto>> results = ();
        foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app.name) ?? ()) {
            if (action.action_code == DPAT_PIPELINE_PROCESSOR || !action.output_type) {
                continue;
            }
            hash<auto> row = {
                "module": mod,
                "app": app.name,
                "action": action.action,
                "action_code": action.action_code,
                "path": action.path,
                "reg_type": action.output_type.getName(),
                "reg_class": action.output_type.className(),
            };
            try {
                row += SandboxManager::callGoverned(\ActionOutputTypesCheck::checkAction(), locked,
                    (app, action, credentials));
            } catch (hash<ExceptionInfo> ex) {
                row.status = "error";
                row.error = ex.err + ": " + ex.desc;
            }
            push results, row;
        }
        printf("%s\n", make_json({
            "module": mod,
            "app": app.name,
            "results": results,
        }));
    }

    static hash<auto> checkAction(hash<DataProviderAppInfo> app, hash<DataProviderActionInfo> action,
            list<string> credentials) {
        AbstractDataProvider prov = getProvider(app, action, credentials);
        return compareActionWithProvider(action, prov);
    }

    static hash<auto> compareActionWithProvider(hash<DataProviderActionInfo> action, AbstractDataProvider prov) {
        string prov_class = prov.className();
        AbstractDataProviderType reg = action.output_type;

        switch (action.action_code) {
            case DPAT_API: {
                *AbstractDataProviderType ptype = prov.getResponseTypeWithOptions();
                if (!ptype) {
                    return {
                        "prov_class": prov_class,
                        "prov_type": NOTHING,
                        "status": "prov_no_response_type",
                    };
                }
                return compareTypes(prov_class, reg, ptype);
            }

            case DPAT_FIND:
            case DPAT_FIND_SINGLE:
            case DPAT_CREATE:
            case DPAT_UPSERT:
            case DPAT_UPDATE:
            case DPAT_DELETE: {
                *hash<string, AbstractDataField> rfields = prov.getRecordType();
                if (!rfields) {
                    return {
                        "prov_class": prov_class,
                        "prov_type": NOTHING,
                        "status": "prov_no_record_type",
                    };
                }
                list<string> pnames = sort(keys rfields);
                *hash<string, AbstractDataField> reg_f = reg.getFields();
                bool via_list = False;
                if (!reg_f && action.action_code == DPAT_FIND && reg.getBaseTypeCode() == NT_LIST) {
                    if (*AbstractDataProviderType elem = reg.getElementType()) {
                        reg_f = elem.getFields();
                        via_list = True;
                    }
                }
                if (!reg_f) {
                    return {
                        "prov_class": prov_class,
                        "prov_type": sprintf("record(%d fields)", pnames.size()),
                        "status": "reg_untyped_vs_prov_record",
                    };
                }
                list<string> rnames = sort(keys reg_f);
                if (rnames == pnames) {
                    return {
                        "prov_class": prov_class,
                        "prov_type": sprintf("record(%d fields)", pnames.size()),
                        "status": via_list ? "match_list_record" : "match_record",
                    };
                }
                hash<string, bool> rset = map {$1: True}, rnames;
                hash<string, bool> pset = map {$1: True}, pnames;
                return {
                    "prov_class": prov_class,
                    "prov_type": sprintf("record(%d fields)", pnames.size()),
                    "only_in_reg": (select rnames, !pset{$1}),
                    "only_in_prov": (select pnames, !rset{$1}),
                    "status": "mismatch_record_fields",
                };
            }

            case DPAT_EVENT: {
                *hash<string, hash<DataProviderMessageInfo>> evts = prov.getEventTypes();
                if (!evts) {
                    return {
                        "prov_class": prov_class,
                        "prov_type": NOTHING,
                        "status": "prov_no_event_types",
                    };
                }
                foreach hash<auto> i in (evts.pairIterator()) {
                    if (i.value.type) {
                        hash<auto> cmp = {} + compareTypes(prov_class, reg, i.value.type);
                        if (cmp.status =~ /^match/) {
                            cmp.event_id = i.key;
                            return cmp;
                        }
                    }
                }
                if (evts.size() == 1) {
                    string eid = evts.firstKey();
                    *AbstractDataProviderType et = evts{eid}.type;
                    if (et) {
                        hash<auto> cmp = {} + compareTypes(prov_class, reg, et);
                        cmp.event_id = eid;
                        return cmp;
                    }
                }
                return {
                    "prov_class": prov_class,
                    "prov_type": sprintf("events(%y)", keys evts),
                    "status": "mismatch_event",
                };
            }
        }
        return {
            "prov_class": prov_class,
            "status": "unhandled_action_code",
        };
    }

    static hash<auto> compareTypes(string prov_class, AbstractDataProviderType reg,
            AbstractDataProviderType prov_t) {
        string rname = reg.getName();
        string pname = prov_t.getName();
        string rcls = reg.className();
        string pcls = prov_t.className();
        *hash<string, AbstractDataField> rf = reg.getFields();
        *hash<string, AbstractDataField> pf = prov_t.getFields();
        *list<string> rnames = rf ? sort(keys rf) : NOTHING;
        *list<string> pnames = pf ? sort(keys pf) : NOTHING;

        if (!rf && !pf && reg.getBaseTypeCode() == NT_LIST && prov_t.getBaseTypeCode() == NT_LIST) {
            *AbstractDataProviderType re = reg.getElementType();
            *AbstractDataProviderType pe = prov_t.getElementType();
            if (re && pe) {
                hash<auto> sub_cmp = {} + compareTypes(prov_class, re, pe);
                sub_cmp.prov_type = pname;
                sub_cmp.prov_class_type = pcls;
                sub_cmp.via_list = True;
                return sub_cmp;
            }
        }

        if (rcls == pcls && rname == pname && rnames == pnames) {
            return {
                "prov_class": prov_class,
                "prov_type": pname,
                "prov_class_type": pcls,
                "status": "match_exact",
            };
        }
        if (rnames && pnames && rnames == pnames) {
            return {
                "prov_class": prov_class,
                "prov_type": pname,
                "prov_class_type": pcls,
                "status": "match_fields_diff_name",
            };
        }
        if (!rnames && !pnames) {
            if (reg.getBaseTypeName() == prov_t.getBaseTypeName()) {
                return {
                    "prov_class": prov_class,
                    "prov_type": pname,
                    "prov_class_type": pcls,
                    "status": "match_base_no_fields",
                };
            }
            return {
                "prov_class": prov_class,
                "prov_type": pname,
                "prov_class_type": pcls,
                "prov_base": prov_t.getBaseTypeName(),
                "status": "mismatch_base_no_fields",
            };
        }
        hash<string, bool> rset = map {$1: True}, rnames ?? ();
        hash<string, bool> pset = map {$1: True}, pnames ?? ();
        return {
            "prov_class": prov_class,
            "prov_type": pname,
            "prov_class_type": pcls,
            "only_in_reg": (select (rnames ?? ()), !pset{$1}),
            "only_in_prov": (select (pnames ?? ()), !rset{$1}),
            "status": "mismatch_fields",
        };
    }

    private static *hash<auto> getSubtypeOptions(AbstractConnection conn, hash<DataProviderActionInfo> action,
            *hash<auto> values) {
        if (action.action_code != DPAT_EVENT || !action.subtype) {
            return NOTHING;
        }
        *hash<auto> known = conn.getDataProviderSubtypes(){action.subtype};
        return map {$1.key: $1.value}, values.pairIterator(), known.hasKey($1.key) && action.options.hasKey($1.key);
    }

    private static AbstractDataProvider getProvider(hash<DataProviderAppInfo> app,
            hash<DataProviderActionInfo> action, list<string> credentials, *hash<auto> values) {
        AbstractDataProvider prov;
        if (app.scheme) {
            if (app.scheme == "ftp" && action.action_code != DPAT_EVENT) {
                # FtpConnection::getDataProvider() connects immediately; construct FtpClientDataProvider with an
                # unconnected FtpClient so FTP API actions can be checked offline
                prov = Class::forName("FtpClientDataProvider").newObject(new FtpClient("ftp://" + NoServer));
            } else {
                AbstractConnection conn = createConnection(app.scheme, credentials);
                if (!ConnectionSchemeCache::getSchemeEx(app.scheme).schemes{conn.getType()}) {
                    throw "WRONG-CONNECTION-TYPE", sprintf("a connection made for %y has type %y", app.scheme,
                        conn.getType());
                }
                if (!conn.hasDataProvider()) {
                    throw "NO-DATA-PROVIDER", sprintf("connections of type %y have no data provider", conn.getType());
                }
                prov = conn.getDataProvider(action.subtype, getSubtypeOptions(conn, action, values));
            }
        } else {
            if (action.cls_mod) {
                load_module(action.cls_mod);
            }
            hash<auto> opts = map {$1.key: $1.value.example_value ?? NoValue}, action.options.pairIterator(),
                $1.value.loc == "constructor" && $1.value.required && !exists $1.value.default_value;
            prov = opts ? Class::forName(action.cls).newObject(opts) : Class::forName(action.cls).newObject();
        }
        foreach string segment in (action.path[1..].split("/")) {
            if (!segment.val()) {
                continue;
            }
            if (*string name = (segment =~ x/^\{([^\}]+)\}$/)[0]) {
                *hash<auto> option = action.path_vars{name} ?? action.options{name};
                segment = (option.example_value ?? option.allowed_values[0].value ?? prov.getChildProviderNames()[0]
                    ?? "x").toString();
            }
            prov = prov.getChildProviderEx(segment);
        }
        return prov;
    }

    private static list<string> findCredentials(string scheme) {
        hash<auto> options = ConnectionSchemeCache::getSchemeEx(scheme).options;
        foreach list<string> credentials in (CredentialOptions) {
            if (!options{credentials}) {
                continue;
            }
            try {
                createConnection(scheme, credentials).getDataProvider();
                return credentials;
            } catch () {
            }
        }
        return ();
    }

    private static AbstractConnection createConnection(string scheme, list<string> credentials, *string host) {
        hash<ConnectionSchemeInfo> info = ConnectionSchemeCache::getSchemeEx(scheme);
        hash<string, bool> names = map {$1: True}, credentials;
        names += map {trim($1): True}, ((info.required_options ?? "").split("|")[0] ?? "").split(",");
        hash<auto> opts = map {$1.key: getValue($1.key, $1.value)}, info.options.pairIterator(),
            ($1.value.required || names{$1.key} || HostOptions{$1.key}) && !exists $1.value.default_value;
        return info.cls.newObject({
            "name": "test",
            "desc": "test",
            "url": sprintf("%s://%s%s", scheme, Logins{scheme}, host ?? Hosts{scheme} ?? NoServer),
            "opts": opts,
        });
    }

    private static auto getValue(string name, hash<ConnectionOptionInfo> option) {
        if (option.allowed_values) {
            return option.allowed_values[0].value;
        }
        switch (option.type) {
            case /int/: return 1;
            case /bool/: return True;
            case /hash/: return {};
            case /list/: return ();
        }
        return name =~ /_url$/ ? "https://" + NoServer : "test";
    }
}
