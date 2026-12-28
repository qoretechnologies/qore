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
                "send-message": "server",
                "watch-channel-messages": "server",
                "watch-guild-messages": "server",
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
                "watch-event-change": "server",
                "watch-event-delete": "server",
                "watch-event-new": "server",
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
            "LinkedInOrganizations": {
                "new-post": "options",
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

        #! The errors of an action whose path, connection, or data provider is wrong: these are never an exception
        const WrongActionErrors = {
            "INVALID-CHILD-PROVIDER": True,
            "NO-DATA-PROVIDER": True,
            "RUNTIME-OVERLOAD-ERROR": True,
            "WRONG-CONNECTION-TYPE": True,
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
            "GenericRest": True,
            "MCP": True,
            "Milvus": True,
            "Ollama": True,
            "OpenSearch": True,
            "Qdrant": True,
            "SGLang": True,
            "Weaviate": True,
        };

        #! The number of modules that are checked in one process
        const BatchSize = 10;

        #! Modules that are not checked: their actions come from other modules
        const SkipModules = {
            "RestClientDataProvider": True,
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
    }

    actionsTest(list<string> batch) {
        # a module can register the applications of other modules as well
        hash<string, hash<auto>> apps = map {$1.app: $1}, checkModules(batch);
        int checked = 0;
        int missing = 0;
        int errors = 0;
        hash<string, list<string>> without = {};
        hash<string, hash<auto>> differences = {};
        # the actions that were not checked, with the errors
        hash<string, hash<auto>> unchecked = {};
        # the exceptions that are none any more
        list<string> checked_exceptions = ();
        list<string> without_tls = ();
        foreach hash<auto> info in (apps.iterator()) {
            checked += info.checked;
            if (info.without) {
                without{info.app} = sort(info.without);
                missing += info.without.size();
            }
            if (info.differences) {
                differences{info.app} = info.differences;
            }
            if (info.errors) {
                map errors += $1.size(), info.errors.iterator();
                foreach hash<auto> i in (info.errors.pairIterator()) {
                    printf("%s: not checked: %s: %s\n", info.app, i.key, sort(i.value).join(", "));
                    map unchecked{info.app}{$1} = i.key, i.value,
                        WrongActionErrors{i.key} || (!Unchecked{info.app}{$1} && !Unchecked{info.app}."*");
                }
            }
            *hash<string, bool> failed = map {$1: True}, (foldl $1 + $2, (info.errors ?? {}).iterator()) ?? ();
            if (info.protocol == "http" && !OwnServers{info.app}) {
                without_tls += info.app;
            }
            if (info.protocol != "http" && OwnServers{info.app}) {
                checked_exceptions += info.app;
            }
            foreach string action in (keys Unchecked{info.app}) {
                if (action == "*" ? !failed : !failed{action}) {
                    checked_exceptions += sprintf("%s/%s", info.app, action);
                }
            }
        }
        printf("%d applications: %d actions with fields, %d without, %d not checked\n", apps.size(), checked,
            missing, errors);
        # the modules of the batch register actions with fields, or only ones that cannot be checked here
        assertTrue(checked || errors || !apps, sprintf("actions whose request type has fields: %d", checked));
        assertEq({}, without, "actions whose request type has no fields");
        # a step with such an option fails with its first request, and a user cannot set a required value without one
        assertEq({}, differences, "actions whose data provider does not fit their form");
        # an application makes no step without the data provider of its action
        assertEq({}, unchecked, "actions whose data provider cannot be created, with the error");
        assertEq((), without_tls, "applications of public services whose connections do not use HTTPS");
        assertEq((), checked_exceptions, "exceptions in Unchecked and OwnServers that are none");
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
                    # a binary module that the module needs is not installed on this host
                    printf("%s: cannot be loaded here\n", mod);
                    continue;
                }
                assertEq(0, rc, sprintf("%s: %s", mod, rc ? out : "checked"));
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
