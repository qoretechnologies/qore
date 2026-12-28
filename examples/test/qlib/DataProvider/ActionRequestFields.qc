# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the ActionRequestFields-<n>.qtest tests: each runs one part of them (see addPartCase() and Parts), so
# that each takes a short time, and together they run every case

#! The request type of every action with a form has fields (qore#10125)
/** An application passes the values of an action's form to the data provider of the action only if the provider's
    request type has fields; if the type has none, the provider gets the value of the option \c data, and all other
    values are lost.  That happens if the fields are given to the constructor of
    @ref DataProvider::HashDataType "HashDataType" as a plain hash, which the constructor takes for the options of
    the type.

    The sources of all modules are searched for such types, and the request types of the actions of all modules that
    register actions are checked by \c ActionRequestFieldsCheck.q in separate processes.  An action whose data provider
    cannot be created there is not checked by the latter; the applications with such actions are listed below.
*/
class ActionRequestFieldsBase inherits QUnit::Test {
    public {
        #! Types that are still made without their fields: file -> type names
        const KnownTypes = {};

        #! Actions that cannot be checked here: application -> action, or "*" for all -> the reason
        /** Every reason is something that this check cannot have:
            - \c file: the data provider reads a file when it is created
            - \c login: the data provider needs real credentials
            - \c options: the data provider cannot be created with invented options
            - \c server: the data provider needs an answer of its server
        */
        const Unchecked = {
            "BusinessCentral": {
                "create-record": "server",
                "delete-records": "server",
                "find-records": "server",
                "find-single-record": "server",
                "update-records": "server",
            },
            "Csv": {
                "read": "file",
            },
            "DataGenerator": {
                "generate-from-template": "options",
            },
            "Db": {
                "*": "options",
            },
            "Discord": {
                "guild-info": "server",
            },
            "Dynamics": {
                "*": "login",
            },
            "Edifact": {
                "read": "file",
                "schema": "options",
                "schema-summary": "options",
            },
            "EmpathicBuilding": {
                "watch-sensor": "server",
            },
            # the module's own test makes the data provider of every action with a server
            "FHIR": {
                "conditional-update-bundle": "server",
                "conditional-update-observation": "server",
                "conditional-update-patient": "server",
                "create-bundle": "server",
                "create-observation": "server",
                "create-patient": "server",
                "delete-bundle": "server",
                "delete-observation": "server",
                "delete-patient": "server",
                "patch-bundle": "server",
                "patch-observation": "server",
                "patch-patient": "server",
                "read-bundle": "server",
                "read-observation": "server",
                "read-patient": "server",
                "search-all-bundle": "server",
                "search-all-observation": "server",
                "search-all-patient": "server",
                "search-bundle": "server",
                "search-observation": "server",
                "search-patient": "server",
                "update-bundle": "server",
                "update-observation": "server",
                "update-patient": "server",
                "validate-bundle": "server",
                "validate-observation": "server",
                "validate-patient": "server",
            },
            "FTP": {
                "delete-file": "server",
                "ftp-file-event": "server",
                "get-file": "server",
                "send-file": "server",
            },
            "FixedLength": {
                "read": "options",
                "write": "options",
            },
            "Gmail": {
                "watch": "options",
                "watch-attachment": "options",
            },
            "GoogleCalendar": {
                "create-event": "server",
                "delete-event": "server",
                "get-event": "server",
                "list-events": "server",
                "quick-add-event": "server",
                "update-event": "server",
            },
            "GoogleCloudStorage": {
                "*": "login",
            },
            "Grok": {
                "create-response": "server",
                "stream-response": "server",
            },
            "HL7v2": {
                "read": "file",
                "read-data": "options",
                "schema": "options",
                "schema-summary": "options",
            },
            "MCP": {
                "ping": "server",
            },
            "Memcached": {
                "*": "server",
            },
            "MongoDB": {
                "*": "server",
            },
            "OpenAI": {
                "create-response": "server",
                "delete-file": "server",
                "stream-response": "server",
            },
            "Qdrant": {
                "create-point": "server",
                "search-points": "server",
            },
            "Redis": {
                "*": "server",
            },
            "SMTP": {
                "send-email": "server",
            },
            "Salesforce": {
                "*": "server",
            },
            "ServiceNow": {
                "create-incident": "server",
                "create-record": "server",
                "delete-incidents": "server",
                "delete-records": "server",
                "find-incidents": "server",
                "find-records": "server",
                "find-single-incident": "server",
                "find-single-record": "server",
                "update-incidents": "server",
                "update-records": "server",
            },
            "Smartsheet": {
                "create-row": "server",
                "delete-rows": "server",
                "find-rows": "server",
                "update-rows": "server",
            },
        };

        #! The actions that cannot be used yet, with their fault, and the reason and the issue
        /** Such an action is no failure, but it is shown with every run.  The fault is the error, or the differences
            that the check finds; any other one is a failure.  An action that can be used, and one that does not exist
            any more, is a failure until it is removed from this list
        */
        const OpenActions = {
            "A2A": {
                "task-artifact-update": {
                    "fault": "A2A-TRIGGER-ERROR",
                    "reason": "the trigger cannot receive events yet and says so",
                },
                "task-message-update": {
                    "fault": "A2A-TRIGGER-ERROR",
                    "reason": "the trigger cannot receive events yet and says so",
                },
                "task-status-update": {
                    "fault": "A2A-TRIGGER-ERROR",
                    "reason": "the trigger cannot receive events yet and says so",
                },
            },
            "ClickFunnels": {
                "enrollment-created": {
                    "fault": "INVALID-CHILD-PROVIDER",
                    "reason": "the path of the action has no data provider",
                },
            },
            "ConstantContact": {
                "update-custom-field": {
                    "fault": "requires type",
                    "reason": "the form does not have the type that the request requires (qore#10353)",
                },
            },
            "LinkedInOrganizations": {
                "new-post": {
                    "fault": "CONSTRUCTOR-ERROR",
                    "reason": "the trigger does not get the organization of the form",
                },
            },
        };

        #! The modules of the listed actions of applications whose actions are in more than one module
        /** An action is expected only with its module; another module can load it as well, and it is judged then, too
        */
        const ModuleActions = {
            "FTP": {
                "delete-file": "FtpClientDataProvider",
                "ftp-file-event": "FtpPoller",
                "get-file": "FtpClientDataProvider",
                "send-file": "FtpClientDataProvider",
            },
            "Filesystem": {
                "file-received": "FilePoller",
            },
        };

        #! The actions whose forms fit, but whose requests are not proven for every service, with the reason
        /** They are shown with every run.  An action that does not exist any more is a failure until it is removed from
            this list
        */
        const UnprovenActions = {
            "A2A": {
                "delete-push-notification-config": "only for agents with protocol version 0.3",
                "get-push-notification-config": "only for agents with protocol version 0.3",
                "list-push-notification-configs": "only for agents with protocol version 0.3",
                "set-push-notification-config": "only for agents with protocol version 0.3",
            },
            "Grok": {
                "delete-response": "the address was not compared with the service",
                "get-response": "the address was not compared with the service",
            },
            "Lemlist": {
                "create-lead": "the address was not compared with the service",
                "delete-lead": "the address was not compared with the service",
                "delete-task": "the address was not compared with the service",
                "get-contact": "the address was not compared with the service",
                "get-lead": "the address was not compared with the service",
                "get-task": "the address was not compared with the service",
                "update-contact": "the address was not compared with the service",
                "update-lead": "the address was not compared with the service",
                "update-task": "the address was not compared with the service",
            },
            "Wave": {
                "create-income-expense": "the format of the date and the entry type were not compared with the service",
                "create-transaction": "the format of the date and the entry type were not compared with the service",
            },
        };

        #! The triggers that do not use all values of their forms, with these options
        /** These are no failure, but they are shown with every run.  A trigger that uses such an option,
            and one that does not exist any more, is a failure until it is removed from this list
        */
        const OpenTriggerOptions = {
            "AmazonS3": {
                "new-bucket": ("poll_interval", "start_date"),
                "new-or-updated-file": ("bucket", "poll_interval", "start_date", "prefix", "max_scan_keys"),
            },
            "BigCommerce": {
                "cart-abandoned": ("poll_interval",),
                "cart-created": ("poll_interval",),
                "customer-address-created": ("poll_interval",),
                "customer-address-updated": ("poll_interval",),
                "customer-created": ("poll_interval",),
                "customer-updated": ("poll_interval",),
                "order-created": ("poll_interval",),
                "order-status-updated": ("poll_interval",),
                "order-updated": ("poll_interval",),
                "product-created": ("poll_interval",),
                "shipment-created": ("poll_interval",),
            },
            "Close": {
                "contact-created": ("poll_interval",),
                "contact-deleted": ("poll_interval",),
                "contact-updated": ("poll_interval",),
                "lead-created": ("poll_interval",),
                "lead-deleted": ("poll_interval",),
                "lead-updated": ("poll_interval",),
                "opportunity-created": ("poll_interval",),
                "opportunity-deleted": ("poll_interval",),
                "opportunity-updated": ("poll_interval",),
            },
            "ConstantContact": {
                "new-contact": ("poll_interval",),
                "new-contact-list": ("poll_interval",),
                "new-email-campaign": ("poll_interval",),
            },
            "Deel": {
                "contract-created": ("poll_interval", "start_date"),
                "contract-status-updated": ("poll_interval", "start_date"),
                "contract-terminated": ("poll_interval", "start_date"),
                "invoice-adjustment-created": ("poll_interval", "start_date"),
                "invoice-adjustment-reviewed": ("poll_interval", "start_date"),
                "time-off-created": ("poll_interval", "start_date"),
                "time-off-reviewed": ("poll_interval", "start_date"),
                "time-off-updated": ("poll_interval", "start_date"),
                "timesheet-created": ("poll_interval", "start_date"),
                "timesheet-reviewed": ("poll_interval", "start_date"),
            },
            "Dropbox": {
                "file-modified": ("poll_interval", "path", "recursive", "max_tracked_entries"),
                "new-file": ("poll_interval", "path", "recursive", "max_tracked_entries"),
                "new-folder": ("poll_interval", "path", "recursive", "max_tracked_entries"),
            },
            "FreshBooks": {
                "client-created": ("account_id", "poll_interval"),
                "estimate-created": ("account_id", "poll_interval"),
                "expense-created": ("account_id", "poll_interval"),
                "invoice-created": ("account_id", "poll_interval"),
                "payment-created": ("account_id", "poll_interval"),
            },
            "GoHighLevel": {
                "new-appointment": ("poll_interval",),
                "new-contact": ("poll_interval",),
                "new-message": ("poll_interval",),
            },
            "GoogleDrive": {
                "new-file": ("poll_interval", "folder_id", "drive_id"),
                "new-folder": ("poll_interval", "folder_id", "drive_id"),
            },
            "Linear": {
                "issue-created": ("teamId",),
                "issue-updated": ("teamId",),
            },
            "ServerSentEvents": {
                "msg-received": (
                    "connect_timeout", "data", "headers", "http_version", "last_event_id", "logger",
                    "max_redirects", "password", "proxy", "reconnect", "method", "body", "asyncapi",
                    "asyncapi_channel", "timeout", "token", "token_type", "url", "username", "sseclient"
                ),
            },
            "Square": {
                "customer-created": ("poll_interval",),
                "new-appointment": ("poll_interval",),
                "new-catalog-item": ("poll_interval",),
                "new-invoice": ("poll_interval",),
                "order-created-or-updated": ("poll_interval",),
                "payment-created-or-updated": ("poll_interval",),
                "new-events": ("event_types", "poll_interval"),
            },
            "Squarespace": {
                "order-updated": ("poll_interval",),
                "product-updated": ("poll_interval",),
                "transaction-updated": ("poll_interval",),
            },
            "Tableau": {
                "datasource-created": ("poll_interval",),
                "datasource-deleted": ("poll_interval",),
                "datasource-refresh-failed": ("poll_interval",),
                "datasource-refresh-started": ("poll_interval",),
                "datasource-refresh-succeeded": ("poll_interval",),
                "datasource-updated": ("poll_interval",),
                "watch-datasources": ("poll_interval",),
                "watch-projects": ("poll_interval",),
            },
            "Tally": {
                "form-submission": ("poll_interval",),
            },
            "UnstructuredIo": {
                "job-finished": ("workflow_id", "poll_interval", "start_date"),
            },
            "Wave": {
                "invoice-created": ("businessId",),
            },
            "ZohoBooks": {
                "new-bill": ("organization_id", "poll_interval"),
                "new-customer": ("organization_id", "poll_interval"),
                "new-estimate": ("organization_id", "poll_interval"),
                "new-expense": ("organization_id", "poll_interval"),
                "new-invoice": ("organization_id", "poll_interval"),
                "new-item": ("organization_id", "poll_interval"),
                "new-payment": ("organization_id", "poll_interval"),
                "new-purchaseorder": ("organization_id", "poll_interval"),
                "new-salesorder": ("organization_id", "poll_interval"),
                "new-vendor": ("organization_id", "poll_interval"),
            },
            "ZohoInventory": {
                "new-contact": ("organization_id", "poll_interval"),
                "new-invoice": ("organization_id", "poll_interval"),
                "new-item": ("organization_id", "poll_interval"),
                "new-item-adjustment": ("organization_id", "poll_interval"),
                "new-item-group": ("organization_id", "poll_interval"),
                "new-package": ("organization_id", "poll_interval"),
                "new-purchase-order": ("organization_id", "poll_interval"),
                "new-sales-order": ("organization_id", "poll_interval"),
            },
            "ZohoInvoice": {
                "new-contact": ("organization_id", "poll_interval"),
                "new-estimate": ("organization_id", "poll_interval"),
                "new-expense": ("organization_id", "poll_interval"),
                "new-invoice": ("organization_id", "poll_interval"),
                "new-item": ("organization_id", "poll_interval"),
                "new-project": ("organization_id", "poll_interval"),
            },
        };

        #! The kinds of failures, with their meaning
        const Failures = {
            "without": "actions whose form has fields, and whose request type has none",
            # a step with such an option fails with its first request, or ignores it, and a user cannot set a required
            # value without one
            "differences": "actions whose data provider does not fit their form",
            # an application makes no step without the data provider of its action
            "unchecked": "actions whose data provider cannot be created, with the error",
            "without_tls": "applications of public services whose connections do not use HTTPS",
            "not_open": "actions in OpenActions, OpenTriggerOptions, and UnprovenActions that are not open",
            "no_exception": "exceptions in Unchecked and OwnServers that are none",
        };

        #! The errors that each reason in Unchecked explains; any other error is a failure
        const ExceptionErrors = {
            # the data provider reads a file
            "file": ("FILE-OPEN2-ERROR",),
            # the data provider signs in
            "login": ("CDSRESTCLIENT-ERROR", "GCP-AUTH-ERROR"),
            # the data provider needs options with values that fit each other
            "options": ("CONSTRUCTOR-ERROR", "DATASOURCE-PARSE-ERROR", "EDIFACT-CACHE-ERROR", "HL7V2-PARSE-ERROR",
                "HL7V2-SCHEMA-ERROR", "OPTION-VALUE-ERROR"),
            # the data provider connects to the server
            "server": ("NETWORK-ACCESS-DENIED", "REDIS-CONNECT-ERROR"),
        };

        #! Applications whose users run the server themselves, so that their connections can use HTTP
        /** The connection of any other application uses HTTPS with the type that the application is registered with,
            as the application makes the connection with it
        */
        const OwnServers = {
            "A2A": True,
            "BgeM3FastApi": True,
            "Chroma": True,
            "ElasticSearch": True,
            "FHIR": True,
            # of a module in SkipModules, which others load
            "GenericRest": True,
            "MCP": True,
            "Milvus": True,
            "Ollama": True,
            "OpenSearch": True,
            "Qdrant": True,
            "SGLang": True,
            "Weaviate": True,
        };

        #! The modules of other packages that can be missing; a module that needs one of them is not checked then
        const OptionalModules = {
            "ml": True,
            "mongodb": True,
            "protobuf": True,
            "tokenizer": True,
        };

        #! The number of modules that are checked in one process
        const BatchSize = 10;

        #! Modules that are not checked: their actions come from other modules
        const SkipModules = {
            "RestClientDataProvider": True,
        };

        #! The modules without a snapshot of their actions in action-batch-snapshots.json, with the reason
        /** ActionBatchRegistration.qtest compares the actions and options of all other modules with their snapshots, so
            that none is lost without notice
        */
        const NoSnapshot = {
            "ConnectDataProvider": "it needs a module of another package",
            "RestSchemaActions": "it makes the actions from the schema of a service",
        };

        #! The modules that register actions, by part: ActionRequestFields-<n>.qtest checks part n
        /** The parts take about the same time; a module that registers actions and is in no part fails the case
            "every module that registers actions is in one part" of part 1
        */
        const Parts = (
            # part 1
            (
                "A2aClientDataProvider", "AftershipDataProvider", "AnthropicDataProvider",
                "AssemblyAiDataProvider", "CdsRestDataProvider", "CircleDataProvider",
                "ClickFunnelsDataProvider", "ConvertApiDataProvider", "CsvUtil", "DeelDataProvider",
                "FhirRestDataProvider", "FilePoller", "FreshBooksDataProvider", "GeminiDataProvider",
                "GitHubDataProvider", "GmailDataProvider", "GoHighLevelDataProvider", "Hl7v2Util",
                "KeapDataProvider", "MailgunDataProvider", "MilvusDataProvider", "MistralDataProvider",
                "OpenAiDataProvider", "OpenSearchDataProvider", "PerplexityDataProvider",
                "RedisDataProvider", "SendCloudDataProvider", "SharePointDataProvider",
                "SquareDataProvider", "SquarespaceDataProvider", "StabilityAiDataProvider",
                "UnleashedDataProvider", "UnstructuredDataProvider", "VoyageDataProvider"
            ),
            # part 2
            (
                "ApolloDataProvider", "AwsS3DataProvider", "AzureDocumentIntelligenceDataProvider",
                "BaseLinkerDataProvider", "ChargebeeDataProvider", "Cin7CoreDataProvider",
                "ConnectDataProvider", "DataProviderML", "DbDataProvider", "DeepSeekDataProvider",
                "DeepgramDataProvider", "EasyPostDataProvider", "FileDataProvider",
                "FirecrawlDataProvider", "GeneratorDataProvider", "GoogleDocumentAiDataProvider",
                "GoogleDriveDataProvider", "GroqDataProvider", "ImapClientDataProvider",
                "KatanaDataProvider", "LinkedInDataProvider", "LinkedInOrganizationsDataProvider",
                "LlamaParseDataProvider", "McpClientDataProvider", "MewsRestDataProvider",
                "OneDriveDataProvider", "PdfCoDataProvider", "RestSchemaActions", "SGLangDataProvider",
                "SmartSheetDataProvider", "StripeDataProvider", "UnbounceDataProvider",
                "WaveDataProvider", "WebSocketClient", "XeroDataProvider"
            ),
            # part 3
            (
                "AwsTextractDataProvider", "BedrockDataProvider", "BflDataProvider",
                "BigCommerceDataProvider", "BitlyDataProvider", "CohereDataProvider",
                "CustomerIoDataProvider", "DiscordDataProvider", "DropboxDataProvider", "EdifactUtil",
                "ElasticSearchDataProvider", "ExaDataProvider", "FireworksDataProvider",
                "FixedLengthUtil", "FreshsalesDataProvider", "FtpPoller", "GitLabDataProvider",
                "GoogleCalendarDataProvider", "InsightlyDataProvider", "JinaDataProvider",
                "JotformDataProvider", "KlaviyoDataProvider", "MemcachedDataProvider",
                "MongoDbDataProvider", "OllamaDataProvider", "SalesforceRestDataProvider",
                "SegmentDataProvider", "SystemeIoDataProvider", "TableauDataProvider",
                "WeaviateDataProvider", "YamlDocumentDataProvider", "ZohoBooksDataProvider",
                "ZohoInventoryDataProvider", "ZohoInvoiceDataProvider"
            ),
            # part 4
            (
                "AzureOpenAiDataProvider", "BgeM3FastApiDataProvider", "BitbucketDataProvider",
                "ChromaDataProvider", "CloseDataProvider", "ConfluenceDataProvider",
                "ConstantContactDataProvider", "ElevenLabsDataProvider", "EmpathicBuildingDataProvider",
                "FtpClientDataProvider", "GoogleCloudStorageDataProvider", "GorgiasDataProvider",
                "GrokDataProvider", "HuggingFaceDataProvider", "InstantlyDataProvider",
                "IntercomDataProvider", "JsonFileDataProvider", "KitDataProvider",
                "LemlistDataProvider", "LinearDataProvider", "PaddleDataProvider",
                "PineconeDataProvider", "QdrantDataProvider",
                "ServerSentEventClient", "ServiceNowRestDataProvider", "ShipStationDataProvider",
                "ShippoDataProvider", "SmtpClient", "TallyDataProvider", "TavilyDataProvider",
                "TogetherDataProvider", "VertexAiDataProvider", "WooCommerceDataProvider"
            ),
        );
    }

    private {
        #! the directory of the modules
        string qlib;

        #! the sources of the modules: path in qlib -> source without comments
        hash<string, string> sources;

        #! the modules that register actions
        list<string> modules;

        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;
        addPartCase(1, "the search finds types whose fields are given as options", \searchTest());
        addPartCase(1, "no type is made with its fields as options", \typesTest());
        addPartCase(1, "every module that registers actions is in one part", \partsTest());
        addPartCase(1, "the check fails for every fault that is not listed, and for a wrong list", \judgeTest());
        addPartCase(1, "the lists have only applications of the modules", \listsTest());
        addPartCase(1, "a module that cannot be loaded is a failure unless a binary module is missing",
            \missingModulesTest());
        # the modules of each part are checked in batches, one process each; the name of a case names its modules
        foreach list<string> batch in (getBatches(1)) {
            addPartCase(1, getActionsCaseName(batch), \actionsTest(), (batch,));
        }
        foreach list<string> batch in (getBatches(2)) {
            addPartCase(2, getActionsCaseName(batch), \actionsTest(), (batch,));
        }
        foreach list<string> batch in (getBatches(3)) {
            addPartCase(3, getActionsCaseName(batch), \actionsTest(), (batch,));
        }
        foreach list<string> batch in (getBatches(4)) {
            addPartCase(4, getActionsCaseName(batch), \actionsTest(), (batch,));
        }
        set_return_value(main());
    }

    #! Returns the modules of the part in batches of at most BatchSize modules
    private static list<list<string>> getBatches(int case_part) {
        list<list<string>> rv = ();
        list<string> mods = Parts[case_part - 1];
        while (mods) {
            push rv, extract mods, 0, BatchSize;
        }
        return rv;
    }

    #! Returns the name of the case that checks the modules
    private static string getActionsCaseName(list<string> batch) {
        return sprintf("the request types of the actions of %s have the options of the forms", batch.join(", "));
    }

    #! Adds the case if it is in the part of this test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        # the sources are searched only by the cases of part 1
        if (part != 1) {
            return;
        }
        qlib = normalize_dir(get_script_dir() + "/../../../../qlib");
        hash<string, bool> found;
        foreach string path in (findSources(qlib)) {
            string source = removeComments(ReadOnlyFile::readTextFile(path));
            string name = path.substr(qlib.size() + 1);
            sources{name} = source;
            if (source =~ /DataProviderActionCatalog::register(App|Action|LazyApp)/) {
                found{(name =~ x/^([^\/.]+)/)[0]} = True;
            }
        }
        modules = sort(select keys found, !SkipModules{$1} && $1 != "DataProvider");
    }

    #! Returns the modules of other packages that the module needs, and that cannot be loaded here
    /** All modules that the module requires in this package are followed; none of them can be missing
    */
    private static *list<string> getMissingModules(string mod) {
        return select ActionRequestFieldsBase::getExternalModules(mod), !ActionRequestFieldsBase::canLoad($1);
    }

    #! Returns the modules of other packages that the module needs
    static list<string> getExternalModules(string mod) {
        string dir = normalize_dir(get_script_dir() + "/../../../../qlib");
        hash<string, bool> external = {};
        hash<string, bool> done = {};
        list<string> todo = (mod,);
        while (todo) {
            string name = shift todo;
            if (done{name}) {
                continue;
            }
            done{name} = True;
            string path = sprintf("%s/%s/%s.qm", dir, name, name);
            if (!is_file(path)) {
                path = sprintf("%s/%s.qm", dir, name);
            }
            if (!is_file(path)) {
                external{name} = True;
                continue;
            }
            foreach string line in (removeComments(ReadOnlyFile::readTextFile(path)).split("\n")) {
                if (*string required = (line =~ x/^%requires(?:\(reexport\))?\s+([\w-]+)/)[0]) {
                    # the version of Qore itself is required with this name
                    if (required != "qore") {
                        todo += required;
                    }
                }
            }
        }
        return sort(keys external);
    }

    #! Returns True if the module can be loaded here, in a process of its own
    private static bool canLoad(string mod) {
        int rc;
        backquote(sprintf("'%s' -l %s -ne 'exit(0);' 2>&1", TestInterpreter::qore_interpreter(), mod), \rc);
        return !rc;
    }

    #! Returns True if all these modules can be missing
    private static bool canBeMissing(list<string> missing) {
        return missing && !(select missing, !OptionalModules{$1});
    }

    missingModulesTest() {
        # a module of Qore needs binary modules of other packages; they are found through the modules that it requires
        list<string> external = getExternalModules("LemlistDataProvider");
        assertTrue(inlist("json", external), sprintf("%y", external));
        assertEq((), (select external, is_dir(qlib + "/" + $1) || is_file(qlib + "/" + $1 + ".qm")));
        # each is a module of another package
        assertEq(("no-such-module",), getExternalModules("no-such-module"));
        assertFalse(canLoad("no-such-module"));
        assertTrue(canLoad("json"));
        # a wrong name is no missing module
        assertTrue(canBeMissing(("ml", "tokenizer")));
        assertFalse(canBeMissing(("ml", "no-such-module")));
        assertFalse(canBeMissing(()));
        # each module that can be missing is needed by a module of a part
        hash<string, bool> needed = {};
        foreach list<string> mods in (Parts) {
            map needed += (map {$1: True}, getExternalModules($1)), mods;
        }
        assertEq((), (select keys OptionalModules, !needed{$1}));
    }

    #! Returns the sources of the modules in the directory
    private static list<string> findSources(string dir) {
        list<string> rv = ();
        foreach string entry in (glob(dir + "/*")) {
            if (is_dir(entry)) {
                rv += findSources(entry);
            } else if (entry =~ /\.(qc|qm)$/) {
                rv += entry;
            }
        }
        return rv;
    }

    #! Returns the names of the types in the source whose fields are the options of the constructor
    static list<string> findTypes(string source) {
        # a hash that gives a key its own hash, or a constant with fields, in the place of the options
        return (source =~ x/\bHashDataType\(\s*"([^"]*)"\s*,\s*\{\s*(?:"[^"]*"|\w+)\s*:\s*\{/g ?? ())
            + (source =~ x/\bHashDataType\(\s*"([^"]*)"\s*,\s*(?:\w+::)*\w*Fields?\b\s*[,+)]/g ?? ());
    }

    #! Returns the source without its comment lines
    static string removeComments(string source) {
        source =~ s/^[ \t]*#[^\n]*//mg;
        source =~ s/\/\*.*?\*\///sg;
        return source;
    }

    searchTest() {
        # two types in one source, with a plain hash
        assertEq(("GetRequest", "GetResponse"), findTypes("const A = new HashDataType(\"GetRequest\", {\n"
            "    \"id\": {\n        \"type\": StringType,\n    },\n});\n"
            "const B = new HashDataType(\"GetResponse\", {\n    \"code\": {\"type\": IntType},\n});\n"));
        # with constants
        assertEq(("OrderType",), findTypes("constructor() : HashDataType(\"OrderType\", Fields) {"));
        assertEq(("GetRequest",), findTypes("new HashDataType(\"GetRequest\",\n    Base::OrganizationIdField + {\n"));
        # fields that are given as such, options, and tags
        assertEq((), findTypes("new HashDataType(\"GetRequest\").addQoreFields({\n    \"id\": {"));
        assertEq((), findTypes("new HashDataType(\"GetRequest\", {\n    \"id\": new QoreDataField({"));
        assertEq((), findTypes("new HashDataType(\"GetRequest\", {\"qore.no_null\": True})"));
        assertEq((), findTypes("new HashDataType(\"GetRequest\", fields)"));
        assertEq((), findTypes("new HashDataType(\"GetRequest\", GetRequest::makeFields())"));
        # comments
        assertEq("\n\nA\n", removeComments("  # new HashDataType(\"X\", {\n/** one\n    two */\nA\n"));
    }

    typesTest() {
        assertTrue(sources.size() > 1000, sprintf("sources: %d", sources.size()));
        hash<string, list<string>> types = map {$1.key: findTypes($1.value)}, sources.pairIterator(),
            findTypes($1.value).val();
        foreach string file in (keys types + keys KnownTypes) {
            assertEq(KnownTypes{file}, types{file}, file);
        }
    }

    partsTest() {
        assertTrue(modules.size() > 100, sprintf("modules with actions: %d", modules.size()));
        # each part has its test and its line in the constructor
        assertEq(4, Parts.size(), "the parts of Parts");
        list<string> in_parts = sort(foldl $1 + $2, Parts);
        # no module is in two parts or twice in one
        assertEq(in_parts.size(), (map {$1: True}, in_parts).size(), "modules in more than one place");
        # each module that registers actions is in a part, and each module of a part registers actions
        assertEq((), keys ((map {$1: True}, modules) - in_parts),
            "modules that register actions and are in no part: add them to Parts in ActionRequestFields.qc");
        assertEq((), keys ((map {$1: True}, in_parts) - modules), "modules of Parts that register no actions");
        # the actions of each module have a snapshot
        hash<auto> snapshots = parse_json(ReadOnlyFile::readTextFile(get_script_dir()
            + "/action-batch-snapshots.json"));
        assertEq(sort(keys NoSnapshot), (select in_parts, !snapshots{$1}),
            "modules without a snapshot: see ActionBatchRegistration.qtest");
        # no snapshot is empty
        foreach hash<auto> i in (snapshots.pairIterator()) {
            assertEq((), (map $1.key, i.value.pairIterator(), !$1.value.actions), i.key);
        }
    }

    #! An entry for an application that does not exist would never be used, and never be found by the check of a batch
    listsTest() {
        foreach hash<auto> i in ({
            "ModuleActions": ModuleActions,
            "OpenActions": OpenActions,
            "OpenTriggerOptions": OpenTriggerOptions,
            "OwnServers": OwnServers,
            "UnprovenActions": UnprovenActions,
            "Unchecked": Unchecked,
        }.pairIterator()) {
            assertEq((), findUnknownApps(keys i.value), i.key);
        }
        # a word that is no name of an application is unknown, also if a module has it
        assertEq(("NoSuchApp", "Order"), findUnknownApps(("Lemlist", "Order", "NoSuchApp")));
        # each reason has its errors
        foreach hash<auto> app in (Unchecked.pairIterator()) {
            assertEq((), (select app.value.values(), !ExceptionErrors{$1}), app.key);
        }
    }

    #! Returns the names that no module with actions, also none that is not checked itself, gives to an application
    private list<string> findUnknownApps(list<string> names) {
        hash<string, bool> mods = (map {$1: True}, modules) + SkipModules;
        hash<string, bool> unknown = map {$1: True}, names;
        foreach hash<auto> i in (sources.pairIterator()) {
            if (mods{(i.key =~ x/^([^\/.]+)/)[0]}) {
                map remove unknown{$1}, keys unknown, i.value.find("AppName = \"" + $1 + "\"") >= 0;
            }
        }
        return sort(keys unknown);
    }

    actionsTest(list<string> batch) {
        list<hash<auto>> apps = checkModules(batch);
        hash<auto> result = ActionRequestFieldsBase::judge(apps, OpenActions,
            ActionRequestFieldsBase::getExpected(OpenTriggerOptions, batch, apps),
            ActionRequestFieldsBase::getExpected(Unchecked, batch, apps), OwnServers, UnprovenActions);
        map printf("%s\n", $1), result.lines;
        hash<string, int> count = result.count;
        printf("%d applications with %d actions: %d fit their form, %d have a form from their data provider, %d have "
            "no input, %d are not checked, %d are open\n", count.apps, count.actions, count.checked, count.dynamic,
            count.no_input, count.errors, count.open);
        # the modules of the batch register actions with fields, or only ones that cannot be checked here
        assertTrue(count.checked || count.errors || !count.apps,
            sprintf("actions whose request type has fields: %d", count.checked));
        map assertEq({}, result.failures{$1.key}, $1.value), Failures.pairIterator();
    }

    #! Returns the entries of a list whose actions must be in the results of the batch, or are there
    /** @param entries entries by application and action, see ModuleActions
        @param batch the modules that were checked
        @param apps the results of the applications (see ActionRequestFieldsCheck.q)
    */
    static hash<auto> getExpected(hash<auto> entries, list<string> batch, list<hash<auto>> apps) {
        hash<string, bool> found = {};
        foreach hash<auto> info in (apps) {
            map found{info.app + "/" + $1} = True, info.actions;
        }
        foreach hash<auto> app in (ModuleActions.pairIterator()) {
            foreach hash<auto> i in (app.value.pairIterator()) {
                if (!inlist(i.value, batch) && !found{app.key + "/" + i.key}) {
                    remove entries{app.key}{i.key};
                }
            }
        }
        return entries;
    }

    #! Returns True if the fault of an action is the one of its entry in the list of open actions
    private static bool isSameFault(softlist<auto> listed, softlist<auto> found) {
        return sort(listed) == sort(found);
    }

    #! Judges the results of the check
    /** @param apps the results of the applications (see ActionRequestFieldsCheck.q)
        @param open_actions see OpenActions
        @param open_options see OpenTriggerOptions
        @param exceptions see Unchecked
        @param own_servers see OwnServers
        @param unproven see UnprovenActions

        @return a hash with \c lines: the texts for the output, \c count: numbers, and \c failures: a hash for each key
        of Failures, which is empty if there is no failure of this kind
    */
    static hash<auto> judge(list<hash<auto>> apps, hash<auto> open_actions, hash<auto> open_options,
            hash<auto> exceptions, hash<string, bool> own_servers, hash<auto> unproven = {}) {
        list<string> lines = ();
        hash<string, int> count = {
            "apps": 0, "actions": 0, "checked": 0, "dynamic": 0, "no_input": 0, "errors": 0, "open": 0,
        };
        hash<string, hash<auto>> failures = map {$1: {}}, keys Failures;
        # a module can register the applications of other modules as well
        foreach hash<auto> info in ((map {$1.app: $1}, apps).iterator()) {
            string app = info.app;
            ++count.apps;
            count.actions += info.actions.size();
            count.checked += info.checked;
            foreach string kind in (("no_input", "dynamic")) {
                if (info{kind}) {
                    count{kind} += info{kind}.size();
                    lines += sprintf("%s: %s: %s", app, kind == "dynamic"
                        ? "not compared, the form comes from the data provider" : "no input",
                        sort(info{kind}).join(", "));
                }
            }

            # the faults of each action: the name of the failure and its value
            hash<string, hash<auto>> faults = map {$1: {"failure": "without", "value": True}}, info.without;
            foreach hash<auto> i in (info.differences.pairIterator()) {
                faults{i.key} = {"failure": "differences", "value": i.value};
            }
            hash<string, string> errors = {};
            foreach hash<auto> i in (info.errors.pairIterator()) {
                count.errors += i.value.size();
                lines += sprintf("%s: not checked: %s: %s", app, i.key, sort(i.value).join(", "));
                foreach string action in (i.value) {
                    errors{action} = i.key;
                    *string why = exceptions{app}{action} ?? exceptions{app}."*";
                    if (!why || !inlist(i.key, ExceptionErrors{why})) {
                        faults{action} = {"failure": "unchecked", "value": i.key};
                    }
                }
            }

            foreach hash<auto> i in (faults.pairIterator()) {
                # the options that a trigger is known to ignore; any other difference is a failure
                list<string> known = (map "ignores " + $1, open_options{app}{i.key}) ?? ();
                if (known && i.value.failure == "differences" && sort(known) == sort(i.value.value)) {
                    ++count.open;
                    lines += sprintf("%s: open: %s: %s", app, i.key, known.join(", "));
                    continue;
                }
                *hash<auto> open = open_actions{app}{i.key};
                if (open && isSameFault(open.fault, i.value.value)) {
                    ++count.open;
                    lines += sprintf("%s: open: %s: %s", app, i.key, open.reason);
                    continue;
                }
                failures{i.value.failure}{app}{i.key} = i.value.value;
            }

            # the entries of the lists that are no exception
            hash<string, bool> names = map {$1: True}, info.actions;
            foreach hash<auto> i in (unproven{app}.pairIterator()) {
                if (names{i.key}) {
                    lines += sprintf("%s: not proven: %s: %s", app, i.key, i.value);
                } else {
                    failures.not_open{app}{i.key} = "does not exist";
                }
            }
            foreach string action in (keys (open_actions{app} + open_options{app})) {
                if (!names{action}) {
                    failures.not_open{app}{action} = "does not exist";
                } else if (!faults{action}) {
                    failures.not_open{app}{action} = "can be used";
                }
            }
            foreach string action in (keys exceptions{app}) {
                if (action == "*" ? !errors : !errors{action}) {
                    failures.no_exception{app}{action} = True;
                }
            }
            if (info.protocol == "http" && !own_servers{app}) {
                failures.without_tls{app} = True;
            }
            if (info.protocol != "http" && own_servers{app}) {
                failures.no_exception{app}.OwnServers = True;
            }
        }
        return {"lines": lines, "count": count, "failures": failures};
    }

    #! The check fails for a broken step that is not listed, and for a listed step that can be used or does not exist
    judgeTest() {
        hash<auto> app = {
            "app": "Test",
            "actions": ("a", "b", "c", "d", "e", "f"),
            "checked": 1,
            "without": (),
            "no_input": ("f",),
            "dynamic": ("e",),
            "differences": {"b": ("refuses id",), "c": ("ignores poll", "ignores mailbox")},
            "errors": {"INVALID-CHILD-PROVIDER": ("d",)},
            "protocol": "https",
        };
        hash<auto> open_b = {"fault": "refuses id", "reason": "reason 1"};
        hash<auto> open_d = {"fault": "INVALID-CHILD-PROVIDER", "reason": "reason 2"};
        hash<auto> open_actions = {
            "Test": {"b": open_b, "d": open_d},
            "Other": {"x": {"fault": "error", "reason": "reason 3"}},
        };
        hash<auto> open_options = {"Test": {"c": ("mailbox", "poll")}};
        code run = hash<auto> sub (hash<auto> changes, hash<auto> oa, hash<auto> oo, hash<auto> ex = {}) {
            return ActionRequestFieldsBase::judge((app + changes,), oa, oo, ex, {});
        };
        code failures = hash<auto> sub (hash<auto> result) {
            return map {$1.key: $1.value.Test}, result.failures.pairIterator(), $1.value;
        };

        # all faults are listed: no failure, and each is shown with its reason
        hash<auto> result = run({}, open_actions, open_options);
        assertEq({}, failures(result) ?? {});
        assertEq((
            "Test: no input: f",
            "Test: not compared, the form comes from the data provider: e",
            "Test: not checked: INVALID-CHILD-PROVIDER: d",
            "Test: open: b: reason 1",
            "Test: open: c: ignores mailbox, ignores poll",
            "Test: open: d: reason 2",
        ), result.lines);
        assertEq({"apps": 1, "actions": 6, "checked": 1, "dynamic": 1, "no_input": 1, "errors": 1, "open": 3},
            result.count);

        # a broken step that is not listed
        assertEq({"differences": {"b": ("refuses id",)}},
            failures(run({}, {"Test": {"d": open_d}}, open_options)));
        assertEq({"unchecked": {"d": "INVALID-CHILD-PROVIDER"}},
            failures(run({}, {"Test": {"b": open_b}}, open_options)));
        assertEq({"without": {"a": True}}, failures(run({"without": ("a",)}, open_actions, open_options)));
        assertEq({"differences": {"c": ("ignores poll", "ignores mailbox")}}, failures(run({}, open_actions, {})));
        # an exception for an error is none for a wrong path
        assertEq({"unchecked": {"d": "INVALID-CHILD-PROVIDER"}},
            failures(run({}, {"Test": {"b": open_b}}, open_options, {"Test": {"d": "server"}})));
        # an exception is only for the errors of its reason
        foreach string error in (("NETWORK-ACCESS-DENIED", "REDIS-CONNECT-ERROR")) {
            assertEq({}, failures(run({"errors": {error: ("d",)}}, {"Test": {"b": open_b}}, open_options,
                {"Test": {"d": "server"}})) ?? {}, error);
            assertEq({"unchecked": {"d": error}}, failures(run({"errors": {error: ("d",)}}, {"Test": {"b": open_b}},
                open_options, {"Test": {"d": "file"}})), error);
        }
        assertEq({"unchecked": {"d": "HASHDECL-ERROR"}}, failures(run({"errors": {"HASHDECL-ERROR": ("d",)}},
            {"Test": {"b": open_b}}, open_options, {"Test": {"*": "server"}})));

        # a listed step with another fault than the listed one
        assertEq({"unchecked": {"d": "HASHDECL-ERROR"}},
            failures(run({"errors": {"HASHDECL-ERROR": ("d",)}}, open_actions, open_options)));
        assertEq({"differences": {"b": ("refuses id", "requires name")}}, failures(run(
            {"differences": app.differences + {"b": ("refuses id", "requires name")}}, open_actions, open_options)));
        assertEq({}, failures(run({"differences": app.differences + {"b": ("refuses id", "requires name")}},
            {"Test": {"b": open_b + {"fault": ("requires name", "refuses id")}, "d": open_d}}, open_options)) ?? {});

        # a listed step that can be used, and one that does not exist
        assertEq({"not_open": {"a": "can be used"}},
            failures(run({}, {"Test": open_actions.Test + {"a": open_b}}, open_options)));
        assertEq({"not_open": {"b": "can be used"}},
            failures(run({"differences": app.differences - "b"}, open_actions, open_options)));
        assertEq({"not_open": {"z": "does not exist"}},
            failures(run({}, {"Test": open_actions.Test + {"z": open_b}}, open_options)));
        # a trigger that ignores fewer or more options than listed
        assertEq({"differences": {"c": ("ignores poll",)}},
            failures(run({"differences": app.differences + {"c": ("ignores poll",)}}, open_actions, open_options)));
        assertEq({"differences": {"c": ("ignores poll", "ignores mailbox")}},
            failures(run({}, open_actions, {"Test": {"c": ("poll",)}})));
        assertEq({"not_open": {"c": "can be used"}},
            failures(run({"differences": app.differences - "c"}, open_actions, open_options)));

        # an action that is not proven is shown and is no failure
        result = ActionRequestFieldsBase::judge((app,), open_actions, open_options, {}, {}, {"Test": {"a": "why"}});
        assertEq({}, failures(result) ?? {});
        assertTrue(inlist("Test: not proven: a: why", result.lines));
        assertEq({"not_open": {"z": "does not exist"}}, failures(ActionRequestFieldsBase::judge((app,), open_actions,
            open_options, {}, {}, {"Test": {"z": "why"}})));

        # the actions of an application in two modules: each is expected with its module, and wherever it is found
        list<hash<auto>> ftp = ({"app": "FTP", "actions": ("ftp-file-event",)},);
        assertEq(("ftp-file-event",), keys ActionRequestFieldsBase::getExpected(Unchecked, ("FtpPoller",), ftp).FTP);
        ftp[0].actions += "get-file";
        assertEq(("ftp-file-event", "get-file"),
            sort(keys ActionRequestFieldsBase::getExpected(Unchecked, ("FtpPoller",), ftp).FTP));
        assertEq(4, ActionRequestFieldsBase::getExpected(Unchecked, ("FtpPoller", "FtpClientDataProvider"), ()).FTP
            .size());
        assertEq(Unchecked.Gmail, ActionRequestFieldsBase::getExpected(Unchecked, (), ()).Gmail);

        # an exception that is none, and a connection without TLS
        assertEq({"no_exception": {"a": True}},
            failures(run({}, open_actions, open_options, {"Test": {"a": "server"}})));
        assertEq({"without_tls": True}, failures(run({"protocol": "http"}, open_actions, open_options)));
    }

    #! Returns the results of the check for the applications of the modules
    private list<hash<auto>> checkModules(list<string> mods) {
        list<hash<auto>> rv = ();
        while (mods) {
            list<string> batch = extract mods, 0, BatchSize;
            (int rc, string out) = runCheck(batch);
            if (!rc) {
                rv += parseResult(out);
                continue;
            }
            # one of the modules cannot be loaded here, or not together with the others
            foreach string mod in (batch) {
                (rc, out) = runCheck((mod,));
                if (rc && out =~ /LOAD-MODULE-ERROR/) {
                    list<string> missing = getMissingModules(mod) ?? ();
                    if (canBeMissing(missing)) {
                        printf("%s: not checked, as it needs modules that are not installed here: %s\n", mod,
                            missing.join(", "));
                        continue;
                    }
                }
                assertEq(0, rc, sprintf("%s: %s", mod, rc ? out : "checked"));
                if (rc) {
                    continue;
                }
                rv += parseResult(out);
            }
        }
        return rv;
    }

    #! Runs the check for the modules in a process of its own and returns its exit code and output
    private static list<auto> runCheck(list<string> mods) {
        int rc;
        string out = backquote(sprintf("'%s' %s '%s/ActionRequestFieldsCheck.q' %s 2>&1",
            TestInterpreter::qore_interpreter(),
            TestInterpreter::quoted_child_interpreter_options(get_script_path()), get_script_dir(), mods.join(" ")),
            \rc);
        return (rc, out);
    }

    #! Returns the results in the output of the check
    private static list<hash<auto>> parseResult(string out) {
        return map parse_json($1), out.split("\n"), $1 =~ /^\{/;
    }
}
