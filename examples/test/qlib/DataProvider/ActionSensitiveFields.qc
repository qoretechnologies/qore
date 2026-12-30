# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

# The cases of the ActionSensitiveFields-<n>.qtest tests (see addPartCase()): each part checks the options of the
# actions that a quarter of the modules of this source tree register, taken in turn in the order of their names; all
# of them in one test took more than two minutes

#! An option of an action, or a field in the value of one
hashdecl ActionFieldInfo {
    #! "app/action: path"
    string label;
    #! the name of the application
    string app;
    #! the name of the option or field
    string name;
    #! its declaration
    hash<auto> info;
    #! the names of the fields from the option to this one; @ref True for an element of a list
    list<auto> path;
}

#! Every option of an action that can hold a credential says so, also the fields in the values of the options
class ActionSensitiveFieldsBase inherits QUnit::Test {
    public {
        #! the number of parts
        const Parts = 4;

        #! the reasons why a name that looks like the one of a credential does not hold one
        const Page = "marks a position in the results of a search";
        const Repeat = "a number that the client makes up so that a repeated request is done once";
        const ObjectName = "the name of an object, a tag or a field";
        const CacheName = "a name that the client makes up for requests that can share a cache or a conversation";
        const Setting = "a setting that describes a login or a signature, without its secret";
        const SecretName = "the name of a secret that the service keeps";
        const TextToken = "a token of a text";
        const PartHeaders = "the headers of a part of a message";
        const TextSignature = "shows that a text comes from the model; it is sent back with the text";
        const ObjectId = "the ID of an object, of use only with the login of the connection";

        #! options and fields that are no credentials: application -> name -> reason
        const Allowed = {
            "A2A": {"pageToken": Page},
            "AWSBedrock": {
                "signature": TextSignature,
                "clientRequestToken": Repeat,
                "clientToken": Repeat,
                "encryptionKeyArn": ObjectName,
                "key": ObjectName,
                "keyPrefix": ObjectName,
                "kmsEncryptionKey": ObjectName,
                "modelKmsKeyArn": ObjectName,
                "nextToken": Page,
                "offerToken": ObjectId,
                "tagKeys": ObjectName,
            },
            "Aftership": {"tracking_key": ObjectId},
            "AmazonS3": {
                "continuation_token": Page,
                "key_marker": Page,
                "object_key": ObjectName,
                "object_keys": ObjectName,
                "source_key": ObjectName,
            },
            "Anthropic": {"conversation_key": CacheName},
            "AssemblyAI": {"session_id": ObjectId, "webhook_auth_header_name": Setting},
            "AwsTextract": {"ClientRequestToken": Repeat, "NextToken": Page, "TagKeys": ObjectName},
            "AzureOpenAI": {
                "key": ObjectName,
                "keys": "keys of the keyboard to press",
                "max_output_tokens": TextToken,
                "max_response_output_tokens": TextToken,
                "prompt_cache_key": CacheName,
                "session": "the settings of a session",
                "token": TextToken,
                "token_limits": TextToken,
            },
            "Bitbucket": {"key": ObjectName},
            "Cohere": {"page_token": Page, "tokens": TextToken},
            "Confluence": {"keys": ObjectName},
            "ConvertApi": {"AuthUsername": "a user name"},
            "CustomerIo": {"device_token": ObjectId},
            "FHIR": {"signature": "the signature of a document, which is sent to be read"},
            "Firecrawl": {
                "key": "a key of the keyboard to press",
                "proxy": "the kind of the proxy servers of the service",
            },
            "FireworksAi": {
                "signature": TextSignature,
                "pageToken": Page,
                "prompt_cache_isolation_key": CacheName,
                "prompt_cache_key": CacheName,
                "roleArnSecret": SecretName,
                "sessionId": ObjectId,
                "trainingSessionId": ObjectId,
            },
            "Github": {
                "secret_scanning": Setting,
                "secret_scanning_ai_detection": Setting,
                "secret_scanning_delegated_alert_dismissal": Setting,
                "secret_scanning_delegated_bypass": Setting,
                "secret_scanning_delegated_bypass_options": Setting,
                "secret_scanning_non_provider_patterns": Setting,
                "secret_scanning_push_protection": Setting,
            },
            "Gitlab": {
                "ci_id_token_sub_claim_components": Setting,
                "external_authorization_classification_label": Setting,
                "key": "the name of a variable, or a public key",
                "page_token": Page,
                "step_up_auth_required_oauth_provider": Setting,
                "tool_approval_for_session_availability": Setting,
            },
            "Gmail": {"hdr": PartHeaders, "pageToken": Page, "snapshot_key": Page},
            "GoogleCalendar": {"pageToken": Page},
            "GoogleCloudStorage": {"page_token": Page},
            "GoogleDocumentAi": {"correctedKeyText": ObjectName, "pageToken": Page, "tokens": TextToken},
            "GoogleDrive": {"page_token": Page},
            "Grok": {"context_key": CacheName, "prompt_cache_key": CacheName},
            "Katana": {"key": ObjectName},
            "LlamaParse": {"page_token": Page},
            "ML-Analytics": {"registry_datasource": "the name of a datasource, or a datasource object"},
            "MistralAi": {
                "signature": TextSignature,
                "token": TextToken,
                "authorization_grant_profiles_supported": Setting,
                "credentials_title": ObjectName,
                "introspection_endpoint_auth_methods_supported": Setting,
                "introspection_endpoint_auth_signing_alg_values_supported": Setting,
                "key": ObjectName,
                "next_page_token": Page,
                "pageToken": Page,
                "page_token": Page,
                "prompt_cache_key": CacheName,
                "registry_secret": SecretName,
                "revocation_endpoint_auth_methods_supported": Setting,
                "revocation_endpoint_auth_signing_alg_values_supported": Setting,
                "search_key": ObjectName,
                "secrets": SecretName,
                "session_id": ObjectId,
                "signature_encoding": Setting,
                "signature_extractor_regex": Setting,
                "signature_payload_pattern": Setting,
                "token_endpoint_auth_methods_supported": Setting,
                "token_endpoint_auth_signing_alg_values_supported": Setting,
            },
            "OpenAI": {"conversation_key": CacheName, "key": ObjectName, "prompt_cache_key": CacheName},
            "OpenSearch": {"query_tokens": TextToken, "typed_keys": Setting},
            "Pinecone": {"paginationToken": Page, "pagination_token": Page},
            "PineconeAdmin": {"paginationToken": Page},
            "Segment": {"key": ObjectName},
            "ShipStation": {"lineItemKey": ObjectId, "orderKey": ObjectId},
            "Shippo": {"signature_confirmation": "asks for the signature of the one who takes the parcel"},
            "Square": {"version_token": "the version of a payment"},
            "Stripe": {
                "off_session": "whether the customer takes part in the payment",
                "request_extended_authorization": "whether the time of a card authorization is extended",
                "request_incremental_authorization": "whether the amount of a card authorization can be raised",
                "company_authorization": "files that show who acts for a company",
                "confirmation_token": ObjectId,
                "session": ObjectId,
            },
            "Tableau": {"auth_setting": Setting},
            "Tally": {"uniqueSubmissionKey": ObjectName},
            "TogetherAi": {
                "keyBased": "how requests are chosen",
                "adaptiveKeyBased": "how requests are chosen",
                "Idempotency-Key": Repeat,
                "key": ObjectName,
                "page_token": Page,
                "routed_experts_key": ObjectName,
                "session_id": ObjectId,
                "tokens": TextToken,
                "value_from_secret": SecretName,
            },
            "UnstructuredIo": {"key": ObjectName},
            "WooCommerce": {"key": ObjectName},
            "SMTP": {"hdr": PartHeaders},
            "Klaviyo": {"l10n_key": ObjectName},
            "JinaAi": {"proxy": "the country of the proxy server of the service"},
            "Xero": {"XeroNetworkKey": "a public key that a contact gives to others"},
        };

        #! options and fields with credentials that each part finds declared: "app/action: path" -> declaration
        const Declared = {
            "A2A/set-push-notification-config: token": "sensitive",
            "AzureOpenAI/create-response: tools[].authorization": "sensitive",
            "Firecrawl/batch-scrape: webhook.headers": SensitiveOptionEntries::RuleHttpHeaders,
            "Firecrawl/crawl: scrapeOptions.headers": SensitiveOptionEntries::RuleHttpHeaders,
            "Firecrawl/parse: headers": SensitiveOptionEntries::RuleHttpHeaders,
            "Firecrawl/scrape: headers": SensitiveOptionEntries::RuleHttpHeaders,
            "FireworksAi/create-supervised-fine-tuning-job: metricsFileSignedUrl": "sensitive",
            "Gitlab/postApiV4ProjectsIdMergeRequestsMergeRequestIidApprove: approval_password": "sensitive",
            "LlamaParse/create-configuration: parameters.webhook_configurations[].webhook_signing_secret": "sensitive",
            "LlamaParse/create-batch: webhook_configurations[].webhook_headers":
                SensitiveOptionEntries::RuleHttpHeaders,
            "LlamaParse/parse-file: http_proxy": "sensitive",
            "LlamaParse/parse-file: webhook_configurations[].webhook_headers": SensitiveOptionEntries::RuleHttpHeaders,
            "LlamaParse/parse-file: webhook_configurations[].webhook_signing_secret": "sensitive",
            "MistralAi/chat-completion: tools[].authorization.value": "sensitive",
            "MistralAi/create-connector: global_headers": "sensitive",
            "MistralAi/create-connector: headers": "sensitive",
            "OpenAI/create-response: tools[].mcp.authorization": "sensitive",
            "OpenAI/create-response: tools[].mcp.headers": SensitiveOptionEntries::RuleHttpHeaders,
            "Stripe/create-account-person: person_token": "sensitive",
            "Stripe/update-connected-account: account_token": "sensitive",
            "Stripe/update-connected-account: settings.paypay_payments.site.in_development.password": "sensitive",
            "Tally/create-form: settings.password": "sensitive",
            "Tally/create-webhook: httpHeaders[].value": "sensitive",
            "Tally/create-webhook: signingSecret": "sensitive",
            "TogetherAi/dedicated-create-remote-model-upload: token": "sensitive",
            "TogetherAi/create-new-deployment: environment_variables[].value": "sensitive",
            "TogetherAi/update-deployment: environment_variables[].value": "sensitive",
            "WooCommerce/create-customer: password": "sensitive",
            "WooCommerce/create-webhook: secret": "sensitive",
        };

        #! the most levels of fields that are looked at
        const MaximumLevels = 12;
    }

    private {
        #! the part of the modules that this test checks
        int part;

        #! the declarations found with a mark: "app/action: path" -> declaration
        hash<string, string> declared = {};

        #! the number of values judged
        int judged = 0;

        #! the declarations found that did not make a value sensitive
        list<string> missed = ();

        #! the paths of the declarations found in the options of an action
        hash<string, list<auto>> paths = {};

        #! the number of options and fields looked at
        int count = 0;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "options of the actions of the modules, first part", \modulesTest());
        addPartCase(2, "options of the actions of the modules, second part", \modulesTest());
        addPartCase(3, "options of the actions of the modules, third part", \modulesTest());
        addPartCase(4, "options of the actions of the modules, fourth part", \modulesTest());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! the names of all modules of this source tree
    private static list<string> getAllModules() {
        Dir d();
        d.chdir(normalize_dir(get_script_dir() + "/../../../../qlib"));
        string path = d.path();
        list<string> names = map $1, d.listDirs(), is_file(path + "/" + $1 + "/" + $1 + ".qm");
        names += map regex_subst($1, "\\.qm$", ""), d.listFiles("\\.qm$");
        return sort(names);
    }

    #! returns True if a module is not loaded as a module of another repository is not installed here
    private static bool needsMissingModule(string desc, list<string> modules) {
        *list<*string> m = (desc =~ x/feature '([^']+)' is not builtin and no module with this name could be found/);
        return m && !inlist(m[0], modules);
    }

    modulesTest() {
        hash<string, bool> before = map {$1.name: True}, DataProviderActionCatalog::getAllApps();
        list<string> all = ActionSensitiveFieldsBase::getAllModules();
        list<string> modules = map all[$1], xrange(part - 1, all.size(), Parts), $1 < all.size();
        assertGt(50, modules.size());
        list<string> errors = ();
        foreach string mod in (modules) {
            try {
                load_module(mod);
            } catch (hash<ExceptionInfo> ex) {
                if (!ActionSensitiveFieldsBase::needsMissingModule(ex.desc, all)) {
                    errors += sprintf("%s: %s: %s", mod, ex.err, ex.desc);
                } else if (m_options.verbose > 1) {
                    printf("%s: %s: %s\n", mod, ex.err, ex.desc);
                }
            }
        }
        assertEq((), errors, "every module is loaded that needs no module of another repository");

        list<string> findings = ();
        hash<string, bool> apps = {};
        foreach hash<DataProviderAppInfo> app in (DataProviderActionCatalog::getAllApps()) {
            if (before{app.name}) {
                continue;
            }
            apps{app.name} = True;
            foreach hash<DataProviderActionInfo> action in (DataProviderActionCatalog::getActions(app.name, False)) {
                foreach hash<auto> i in ((action.options ?? {}).pairIterator()) {
                    checkField(<ActionFieldInfo>{
                        "label": sprintf("%s/%s: %s", app.name, action.action, i.key),
                        "app": app.name,
                        "name": i.key,
                        "info": i.value,
                        "path": cast<list<auto!>>((i.key,)),
                    }, {}, \findings);
                }
                checkValues(app.name + "/" + action.action, action.options);
            }
        }
        assertGt(5, apps.size());
        assertGt(500, count);
        assertEq((), sort(findings), "an option of an action or a field in its value that can hold a credential is "
            "declared \"sensitive\", or with \"sensitive_entries\" if it is a hash of headers; if the name is "
            "misleading, add it to \"Allowed\" with the reason");

        # every declaration that was found makes the value of its field sensitive
        assertEq((), missed);
        assertGe(4 * declared.size(), judged);

        # the declarations that must be there: this also shows that the levels below the options are looked at
        hash<string, string> expected = map {$1.key: $1.value}, Declared.pairIterator(),
            apps{regex_extract($1.key, "^([^/]+)/")[0]};
        assertEq(expected, declared{keys expected} ?? {});
    }

    #! Checks an option or a field, and the fields in its value
    private checkField(hash<ActionFieldInfo> field, hash<string, bool> parents, reference<list<string>> findings) {
        ++count;
        hash<auto> info = field.info;
        if (info.sensitive) {
            declared{field.label} = "sensitive";
            paths{field.label} = field.path;
            return;
        }
        if (info.sensitive_entries) {
            declared{field.label} = info.sensitive_entries.rule;
            paths{field.label} = field.path;
            return;
        }
        int marks = declared.size();
        if (info.type instanceof AbstractDataProviderType) {
            checkType(field, info.type, parents, \findings);
        }
        # with a declared field in it, an option with several values or fields needs no declaration of its own
        if (marks == declared.size() && !SensitiveOptionAudit::DefaultAllowedOptions{field.name}
            && !Allowed{field.app}{field.name}
            && (SensitiveOptionAudit::isCredentialOption(field.name, info)
                || SensitiveOptionAudit::isHeaderOption(field.name, info)
                || isProxyOption(field.name, info))) {
            findings += field.label;
        }
    }

    #! Values with a credential in each of the declared fields of an action are judged as a program does it
    /** As the options of the action, and as those of a data provider with the same types
    */
    private checkValues(string action, *hash<string, hash<ActionOptionInfo>> options) {
        hash<string, hash<DataProviderOptionInfo>> provider_options = map {
            $1.key: <DataProviderOptionInfo>{"type": $1.value.type, "desc": $1.value.desc ?? $1.key}
                + $1.value{"sensitive", "sensitive_entries"},
        }, options.pairIterator();
        foreach hash<auto> i in (paths.pairIterator()) {
            string option = i.value[0];
            # deeper values are sensitive as a whole
            if (i.value.size() > MaximumLevels) {
                continue;
            }
            hash<auto> secret = {option: makeValue(i.value, 1, declared{i.key})};
            foreach bool display in ((True, False)) {
                foreach hash<auto> declarations in ((options, provider_options)) {
                    *hash<string, hash<SensitiveValueInfo>> found = AbstractDataProvider::getSensitiveEntries(
                        declarations, secret, display);
                    ++judged;
                    if (!found{option}) {
                        push missed, i.key;
                    } else if (sprintf("%y", SensitiveOptionEntries::maskValue(secret{option}, found{option}))
                        =~ /some-secret/) {
                        push missed, i.key + ": the masked value";
                    }
                }
            }
        }
        remove paths;
        paths = {};
    }

    #! Returns a value with a credential in the field with the given path
    private static auto makeValue(list<auto> path, int i, string declaration) {
        if (i == path.size()) {
            switch (declaration) {
                case SensitiveOptionEntries::RuleHttpHeaders:
                    return {"Authorization": "some-secret"};
                case SensitiveOptionEntries::RuleClientOptions:
                    return {"password": "some-secret"};
            }
            return "some-secret";
        }
        auto value = ActionSensitiveFieldsBase::makeValue(path, i + 1, declaration);
        return path[i] === True ? (value,) : {path[i]: value};
    }

    #! Returns @ref True for the URL of a proxy server, which can have a password
    private static bool isProxyOption(string name, hash<auto> info) {
        return name =~ /proxy/i && !info.allowed_values && info.type instanceof AbstractDataProviderType
            && info.type.getBaseTypeCode() == NT_STRING;
    }

    #! Checks the fields of a type
    private checkType(hash<ActionFieldInfo> field, AbstractDataProviderType type, hash<string, bool> parents,
            reference<list<string>> findings) {
        # a type can have itself as the type of a field
        string id = type.uniqueHash();
        if (parents{id} || parents.size() > MaximumLevels) {
            return;
        }
        parents{id} = True;
        if (type instanceof QoreUnionDataType) {
            map checkType(field, $1, parents, \findings), cast<QoreUnionDataType>(type).getUnionTypes();
            return;
        }
        foreach hash<auto> i in ((type.getFields() ?? {}).pairIterator()) {
            hash<auto> attr = i.value.getAttributes() ?? {};
            checkField(<ActionFieldInfo>{
                "label": field.label + "." + i.key,
                "app": field.app,
                "name": i.key,
                "info": {"type": i.value.getType()} + attr{"sensitive", "sensitive_entries", "allowed_values"},
                "path": field.path + i.key,
            }, parents, \findings);
        }
        if (*AbstractDataProviderType element = type.getElementType()) {
            field.label += "[]";
            push field.path, True;
            checkType(field, element, parents, \findings);
        }
    }
}
