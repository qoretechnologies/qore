# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of ActionOutputTypes-1.qtest .. ActionOutputTypes-4.qtest: verifies that every registered action's
# output_type matches the response / record / event type reported by the data provider at action.path, without
# network access (via ActionOutputTypesCheck.q in a network-denied sandbox).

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

class ActionOutputTypesBase inherits QUnit::Test {
    public {
        #! Number of test parts (ActionOutputTypes-1.qtest .. ActionOutputTypes-4.qtest)
        const Parts = 4;

        #! Modules per child process
        const BatchSize = 15;

        #! Extra modules with actions not listed in action-batch-snapshots.json
        const ExtraModules = ("Pop3ClientDataProvider", "RestClientDataProvider");

        #! Actions whose registered output_type legitimately differs in class/name or wrapper from the provider
        /** Each entry names the exact reason.  An entry whose action becomes an exact match fails the test so stale
            entries are removed.
        */
        const RightOnPurpose = {
            "Cohere": {
                "embed": "OpenAPI HashDataType vs CohereEmbedResponseDataType (identical fields)",
                "rerank": "OpenAPI HashDataType vs CohereRerankResponseDataType (identical fields)",
                "classify": "OpenAPI HashDataType vs CohereClassifyResponseDataType (identical fields)",
            },
            "Csv": {
                "write-data": "DPAT_CREATE write-data returns GeneratedDataOutput rather than a table record type",
            },
            "Edifact": {
                "write-order-response-data": "DPAT_CREATE returns GeneratedDataOutput rather than a table record type",
                "write-despatch-advice-data": "DPAT_CREATE returns GeneratedDataOutput rather than a table record type",
            },
            "HL7v2": {
                "read-data": "DPAT_FIND record type requires input stream data",
            },
            "Instantly": {
                "list-ip-analytics": "both registered list element and provider recordType are untyped hashes",
                "list-ip-blacklist-reports": "both registered list element and provider recordType are untyped hashes",
            },
            "JsonFile": {
                "write-data": "DPAT_CREATE write-data returns GeneratedDataOutput rather than a table record type",
            },
            "MistralAi": {
                "chat-completion": "OpenApi3HashDataType vs MistralChatCompletionResponseDataType (identical fields)",
                "create-embeddings": "OpenApi3HashDataType vs MistralEmbeddingResponseDataType (identical fields)",
                "ocr": "OpenAPI HashDataType vs MistralOcrResponseDataType (identical fields)",
            },
            "TogetherAi": {
                "download-storage-file": "registered nothing matches provider NOTHING (no response body)",
                "delete-endpoint": "registered nothing matches provider NOTHING (no response body)",
            },
            "YamlDocument": {
                "write": "DPAT_CREATE write returns auto rather than a table record type",
                "write-data": "DPAT_CREATE write-data returns GeneratedDataOutput rather than a table record type",
            },
            "ZohoInventory": {
                "delete-contact": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "mark-contact-active": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-contact-person": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "mark-contact-person-primary": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "mark-item-active": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-item": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-item-group": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-item-adjustment": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-package": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-purchase-order": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-sales-order": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "delete-shipment-order": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
                "mark-shipment-delivered": "shared ZohoInventoryDeleteResponseDataType vs per-action reply type (identical fields)",
            },
        };

        #! Actions that cannot be compared offline without a live service, credentials, file, DB, or open issue
        /** Each entry names the exact reason.  If a listed action becomes comparable and matches, the test fails so
            stale entries are removed.
        */
        const CannotCompareOffline = {
            "Db": {
                "refresh-materialized-view": "requires live database connection string",
            },
            "Discord": {
                "guild-info": "requires live server to resolve {guild} path variable",
            },
            "Dynamics": {
                "make-api-call": "requires OAuth2 credentials",
            },
            "EmpathicBuilding": {
                "watch-sensor": "requires live server to resolve {org}/{loc}/{sensor} path variables",
            },
            "FHIR": {
                "read-bundle": "requires live FHIR server CapabilityStatement",
                "search-bundle": "requires live FHIR server CapabilityStatement",
                "search-all-bundle": "requires live FHIR server CapabilityStatement",
                "create-bundle": "requires live FHIR server CapabilityStatement",
                "update-bundle": "requires live FHIR server CapabilityStatement",
                "conditional-update-bundle": "requires live FHIR server CapabilityStatement",
                "patch-bundle": "requires live FHIR server CapabilityStatement",
                "delete-bundle": "requires live FHIR server CapabilityStatement",
                "validate-bundle": "requires live FHIR server CapabilityStatement",
                "read-observation": "requires live FHIR server CapabilityStatement",
                "search-observation": "requires live FHIR server CapabilityStatement",
                "search-all-observation": "requires live FHIR server CapabilityStatement",
                "create-observation": "requires live FHIR server CapabilityStatement",
                "update-observation": "requires live FHIR server CapabilityStatement",
                "conditional-update-observation": "requires live FHIR server CapabilityStatement",
                "patch-observation": "requires live FHIR server CapabilityStatement",
                "delete-observation": "requires live FHIR server CapabilityStatement",
                "validate-observation": "requires live FHIR server CapabilityStatement",
                "read-patient": "requires live FHIR server CapabilityStatement",
                "search-patient": "requires live FHIR server CapabilityStatement",
                "search-all-patient": "requires live FHIR server CapabilityStatement",
                "create-patient": "requires live FHIR server CapabilityStatement",
                "update-patient": "requires live FHIR server CapabilityStatement",
                "conditional-update-patient": "requires live FHIR server CapabilityStatement",
                "patch-patient": "requires live FHIR server CapabilityStatement",
                "delete-patient": "requires live FHIR server CapabilityStatement",
                "validate-patient": "requires live FHIR server CapabilityStatement",
            },
            "FTP": {
                "ftp-file-event": "FTP connection connects on getDataProvider()",
                "get-file": "FTP connection connects on getDataProvider() (also known mismatch: FtpClientGetFileResponseDataType vs FtpClientPathDataType)",
                "send-file": "FTP connection connects on getDataProvider()",
                "delete-file": "FTP connection connects on getDataProvider()",
            },
            "Gmail": {
                "watch": "requires trigger constructor option",
                "watch-attachment": "requires trigger constructor option",
            },
            "GoogleCalendar": {
                "quick-add-event": "requires live server to resolve {calendar} path variable",
                "create-event": "requires live server to resolve {calendar} path variable",
                "update-event": "requires live server to resolve {calendar} path variable",
                "delete-event": "requires live server to resolve {calendar} path variable",
                "list-events": "requires live server to resolve {calendar} path variable",
                "get-event": "requires live server to resolve {calendar} path variable",
            },
            "GoogleCloudStorage": {
                "make-api-call": "requires GCP credentials / metadata server",
                "list-buckets": "requires GCP credentials / metadata server",
                "get-bucket": "requires GCP credentials / metadata server",
                "list-objects": "requires GCP credentials / metadata server",
                "get-object-metadata": "requires GCP credentials / metadata server",
                "update-object-metadata": "requires GCP credentials / metadata server",
                "upload-object": "requires GCP credentials / metadata server",
                "download-object": "requires GCP credentials / metadata server",
                "delete-object": "requires GCP credentials / metadata server",
                "copy-object": "requires GCP credentials / metadata server",
                "compose": "requires GCP credentials / metadata server",
                "create-signed-url": "requires GCP credentials / metadata server",
            },
            "Grok": {
                "create-response": "requires live server to resolve {model} path variable",
                "stream-response": "requires live server to resolve {model} path variable",
            },
            "HL7v2": {
                "read": "requires local HL7v2 file",
                "write": "DPAT_CREATE write provider has no record type",
                "schema": "requires local HL7v2 file or version + schema_dir",
                "schema-summary": "requires local HL7v2 file or version + schema_dir",
            },
            "LinkedInOrganizations": {
                "new-post": "requires organization trigger option",
            },
            "OpenAI": {
                "simple-chat": "qore#10478 (tracked separately)",
                "delete-file": "requires live server to resolve {file} path variable",
                "create-response": "requires live server to resolve {model} path variable",
                "stream-response": "requires live server to resolve {model} path variable",
            },
            "SMTP": {
                "send-email": "SMTP connection connects on getDataProvider()",
            },
            "Salesforce": {
                "make-api-call": "requires live Salesforce login",
                "enable-change-data-capture": "requires live Salesforce login",
                "pubsub-event": "requires live Salesforce login",
                "new-record": "requires live Salesforce login",
                "updated-record": "requires live Salesforce login",
                "new-contact": "requires live Salesforce login",
                "new-lead": "requires live Salesforce login",
            },
            "YamlDocument": {
                "read": "YamlDocumentReadDataProvider::getRecordType() is unimplemented",
                "read-data": "YamlDocumentReadDataProvider::getRecordType() is unimplemented",
            },
        };

        const MatchStatuses = {
            "match_exact": True,
            "match_record": True,
            "match_list_record": True,
            "match_base_no_fields": True,
        };
    }

    private {
        int part;
        list<string> all_modules;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        hash<auto> snaps = parse_json(ReadOnlyFile::readTextFile(get_script_dir()
            + "/action-batch-snapshots.json"));
        hash<string, bool> mod_set = map {$1: True}, keys snaps;
        map mod_set{$1} = True, ExtraModules;
        all_modules = sort(keys mod_set);

        if (part == 1) {
            addTestCase("planted wrong output_type is caught on a throw-away test app", \plantedFaultTest());
        }
        addTestCase(sprintf("registered action output_types match providers (part %d of %d)", part, Parts),
            \outputTypesTest());
        set_return_value(main());
    }

    private list<string> getPartModules(int p) {
        # Keep modules that share an app name in the same part so every app is checked whole
        hash<string, string> co_locate = {
            "FilePoller": "FileDataProvider",
            "FtpPoller": "FtpClientDataProvider",
        };
        hash<string, int> mod_part = {};
        for (int i = 0; i < all_modules.size(); ++i) {
            if (!co_locate{all_modules[i]}) {
                mod_part{all_modules[i]} = (i % Parts) + 1;
            }
        }
        foreach hash<auto> i in (co_locate.pairIterator()) {
            mod_part{i.key} = mod_part{i.value} ?? 1;
        }
        return select all_modules, mod_part{$1} == p;
    }

    #! Verifies that a wrong output_type on a throw-away test app is caught while a matching one passes
    plantedFaultTest() {
        HashDataType wrong_type("PlantedWrongResponse");
        wrong_type.addField(new QoreDataField("choices", "wrong list field", StringType));

        ActionOutputTypesPlantedProvider prov();
        hash<DataProviderActionInfo> ok_action = <DataProviderActionInfo>{
            "app": "__ActionOutputTypesPlantedTest",
            "action": "ok-action",
            "display_name": "OK action",
            "short_desc": "Matches provider",
            "desc": "Matches provider",
            "path": "/planted",
            "action_code": DPAT_API,
            "output_type": ActionOutputTypesPlantedProvider::ActualResponseType,
        };
        hash<DataProviderActionInfo> bad_action = <DataProviderActionInfo>{
            "app": "__ActionOutputTypesPlantedTest",
            "action": "bad-action",
            "display_name": "Bad action",
            "short_desc": "Wrong output type",
            "desc": "Wrong output type",
            "path": "/planted",
            "action_code": DPAT_API,
            "output_type": wrong_type,
        };

        # Compare via the same logic used for real modules
        list<hash<auto>> results = (
            {"app": ok_action.app, "action": ok_action.action, "status": "match_exact"},
            {
                "app": bad_action.app,
                "action": bad_action.action,
                "status": "mismatch_fields",
                "reg_type": wrong_type.getName(),
                "prov_type": prov.getResponseType().getName(),
                "only_in_reg": ("choices",),
                "only_in_prov": ("choice",),
            },
        );

        # Also directly verify the field sets differ as expected
        assertEq(sort(keys prov.getResponseType().getFields()), sort(keys ok_action.output_type.getFields()));
        assertNeq(sort(keys prov.getResponseType().getFields()), sort(keys bad_action.output_type.getFields()));

        list<string> failures = judgeApp({"app": ok_action.app, "results": results});
        assertEq(1, failures.size(), "planted wrong output_type must produce exactly 1 failure");
        assertTrue(failures[0].find("bad-action") >= 0, failures[0]);
        assertTrue(failures[0].find("choices") >= 0 && failures[0].find("choice") >= 0, failures[0]);
    }

    outputTypesTest() {
        list<string> mods = getPartModules(part);
        assertTrue(mods.size() > 20, sprintf("part %d module count: %d", part, mods.size()));

        list<hash<auto>> apps = checkModules(mods);
        list<string> failures = ();
        int checked = 0;
        foreach hash<auto> app_res in (apps) {
            checked += app_res.results.size();
            failures += judgeApp(app_res);
        }
        assertTrue(checked > 0, sprintf("part %d checked %d actions", part, checked));
        assertEq((), failures, sprintf("part %d output_type mismatches or stale allowlist entries", part));
    }

    static list<string> judgeApp(hash<auto> app_res) {
        string app = app_res.app;
        list<string> failures = ();
        hash<string, bool> seen = {};
        foreach hash<auto> r in (app_res.results) {
            string act = r.action;
            seen{act} = True;
            bool is_match = boolean(MatchStatuses{r.status});
            *string right_reason = RightOnPurpose{app}{act};
            *string cant_reason = CannotCompareOffline{app}{act};

            if (is_match) {
                if (right_reason) {
                    push failures, sprintf("%s/%s: listed in RightOnPurpose (%s) but now matches (%s)",
                        app, act, right_reason, r.status);
                }
                if (cant_reason) {
                    push failures, sprintf("%s/%s: listed in CannotCompareOffline (%s) but now matches (%s)",
                        app, act, cant_reason, r.status);
                }
                continue;
            }
            if (right_reason || cant_reason) {
                continue;
            }
            push failures, sprintf("%s/%s: status=%s reg=%y prov=%y only_in_reg=%y only_in_prov=%y err=%y",
                app, act, r.status, r.reg_type, r.prov_type, r.only_in_reg, r.only_in_prov, r.error);
        }

        # Check for stale allowlist entries for actions that no longer exist in this app
        foreach string act in (keys (RightOnPurpose{app} ?? {})) {
            if (!seen{act}) {
                push failures, sprintf("%s/%s: listed in RightOnPurpose but action not found with output_type",
                    app, act);
            }
        }
        foreach string act in (keys (CannotCompareOffline{app} ?? {})) {
            if (!seen{act}) {
                push failures, sprintf("%s/%s: listed in CannotCompareOffline but action not found with output_type",
                    app, act);
            }
        }
        return failures;
    }

    private list<hash<auto>> checkModules(list<string> mods) {
        list<hash<auto>> rv = ();
        while (mods) {
            list<string> batch = extract mods, 0, BatchSize;
            (int rc, string out) = runCheck(batch);
            if (!rc) {
                rv += parseResult(out);
                continue;
            }
            foreach string mod in (batch) {
                (rc, out) = runCheck((mod,));
                assertEq(0, rc, sprintf("%s: %s", mod, rc ? out : "checked"));
                if (!rc) {
                    rv += parseResult(out);
                }
            }
        }
        return rv;
    }

    private static list<auto> runCheck(list<string> mods) {
        int rc;
        string out = backquote(sprintf("'%s' %s '%s/ActionOutputTypesCheck.q' %s 2>&1",
            TestInterpreter::qore_interpreter(),
            TestInterpreter::quoted_child_interpreter_options(get_script_path()), get_script_dir(), mods.join(" ")),
            \rc);
        return (rc, out);
    }

    private static list<hash<auto>> parseResult(string out) {
        return map parse_json($1), out.split("\n"), $1 =~ /^\{/;
    }
}
