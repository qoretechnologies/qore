# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectionSchemeCache.qc module for data access and introspection

/* ConnectionSchemeCache.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! Contains all public definitions in the ConnectionProvider module
public namespace ConnectionProvider {
#! Connection provider information
public hashdecl ConnectionSchemeInfo inherits DataProvider::DisplayDescInfo {
    #! Stable logical presentation identity shared by every alias of this scheme
    *string presentation_id;
    #! Exact module owning this scheme's presentation
    *string presentation_owner;
    #! Explicit BCP-47 locale of the scheme's producer text
    *string presentation_source_locale;
    #! Source-bound references for scheme fields and static messages
    *hash<string, hash<DataProvider::ConnectionPresentationSource>> presentation_sources;

    #! Connection scheme set; scheme -> True
    /** The first scheme is the "default" scheme for display
    */
    hash<string, bool> schemes;

    #! Base URL scheme map; base scheme -> connection scheme
    hash<string, string> base_scheme_map;

    #! The connection class
    Class cls;

    #! Connection options: name -> option info
    *hash<string, hash<ConnectionOptionInfo>> options;

    #! Set of sensitive options: name -> True
    *hash<string, bool> sensitive_options;

    #! URL provided automatically?
    bool auto_url = False;

    #! Required option string
    /** format is required option names separated by commas (\c ","); if there are multiple possibilities, they should
        be separated by pipe chars (\c "|""); ex: client_id,client_secret,tenant|token

        All strings must be valid option names in \a options
    */
    *string required_options;

    #! Free-form metadata for the connection
    *hash<auto> metadata;

    #! Messages to be displayed when creating a connection
    *list<hash<UiMessageInfo>> messages;

    #! Any icon info for the connection
    *string icon;

    #! Any image info for the connection
    *string image;
}

#! Prepares a source-owned scheme constant before other schemes reuse its options
/** @param owner exact module name
    @param identity stable logical scheme identity, independent of alias order
    @param source_locale explicit producer BCP-47 locale
    @param info static scheme metadata
    @return typed scheme metadata carrying source references
    @throw DATA-PROVIDER-PRESENTATION-ERROR for invalid identities or message IDs
    @throw I18N-LOCALE-ERROR for an invalid locale
    @par Example
    Use owner ConnectionProvider and identity HttpConnection for the http/https scheme constant.
    @since %ConnectionProvider 3.1
*/
public hash<ConnectionSchemeInfo> sub connection_scheme_presentation(string owner, string identity,
        string source_locale, hash<ConnectionSchemeInfo> info) {
    return cast<hash<ConnectionSchemeInfo>>(
        DataProvider::ConnectionPresentation::prepareScheme(owner, identity, source_locale, info));
}

#! Connection provider type cache class
public class ConnectionSchemeCache {
    public {
        #! Map of known connection schemes to modules
        const hash<string, string> SchemeMap = {
            "a2a": "A2aClient",
            "a2as": "A2aClient",

            "aftership": "AftershipRestClient",

            "agui": "AgUi",
            "aguis": "AgUi",

            "anthropic": "AnthropicRestClient",

            "assemblyai": "AssemblyAiRestClient",

            "awsrests": "AwsRestClient",
            "s3": "AwsRestClient",
            "s3compatible": "AwsRestClient",
            "s3compatibles": "AwsRestClient",

            "aws-textract": "AwsTextractRestClient",

            "azure-documentintelligence": "AzureDocumentIntelligenceRestClient",

            "azure-openai": "AzureOpenAiRestClient",

            "baselinkerrest": "BaseLinkerRestClient",

            "bedrock": "BedrockRestClient",

            "bge-m3": "BgeM3RestClient",
            "bge-m3-fastapi": "BgeM3RestClient",

            "huggingface": "HuggingFaceRestClient",

            "bigcommerceres": "BigCommerceRestClient",

            "bfl": "BflRestClient",

            "billwerkrest": "BillwerkRestClient",
            "billwerkrests": "BillwerkRestClient",

            "bitlyrest": "BitlyRestClient",

            "circlerest": "CircleRestClient",

            "chroma": "ChromaRestClient",
            "chromas": "ChromaRestClient",

            "connect": "ConnectDataProvider",
            "connects": "ConnectDataProvider",

            "cohere": "CohereRestClient",

            # provided by the amqp module
            "amqp": "AmqpDataProvider",
            "amqps": "AmqpDataProvider",

            # provided by the jni module
            "bltcp": "BusyLightDataProvider",
            "blssl": "BusyLightDataProvider",

            "bcrests": "CdsRestClient",
            "cdsrests": "CdsRestClient",
            "dynamics": "CdsRestClient",

            "chargebee": "ChargebeeRestClient",

            "cin7core": "Cin7CoreRestClient",

            "clickfunnelsrest": "ClickFunnelsRestClient",

            "closerest": "CloseRestClient",

            "db": "DbDataProvider",

            "dsio": "DataStreamClientIo",
            "dsios": "DataStreamClientIo",

            "deel": "DeelRestClient",

            "deepgram": "DeepgramRestClient",

            "deepseek": "DeepSeekRestClient",

            "discord": "DiscordRestClient",
            "discordwss": "DiscordWebSocketClient",

            "dropbox": "DropboxRestClient",

            "elevenlabs": "ElevenLabsRestClient",

            "ds": "DataStreamClient",
            "dss": "DataStreamClient",

            "easypostrest": "EasyPostRestClient",
            "easypostrests": "EasyPostRestClient",

            "ebrests": "EmpathicBuildingDataProvider",

            "esrest": "ElasticSearchDataProvider",
            "esrests": "ElasticSearchDataProvider",

            "exa": "ExaRestClient",

            "firecrawlrest": "FirecrawlRestClient",

            "fireworks": "FireworksRestClient",

            "freshbooks": "FreshBooksRestClient",

            "freshsalesrest": "FreshsalesRestClient",

            "gemini": "GeminiRestClient",

            "gohighlevelres": "GoHighLevelRestClient",

            "gorgiasrest": "GorgiasRestClient",

            "groq": "GroqRestClient",

            "qdrantrest": "QdrantDataProvider",
            "qdrantrests": "QdrantDataProvider",

            "gcal": "GoogleRestClient",
            "gdrive": "GoogleRestClient",
            "gmail": "GoogleRestClient",
            "grests": "GoogleRestClient",

            "gcs": "GoogleCloudStorageRestClient",

            "google-documentai": "GoogleDocumentAiRestClient",

            "hue": "HueRestClient",

            "imap": "ImapClient",
            "imaps": "ImapClient",

            "insightlyrest": "InsightlyRestClient",

            "jina": "JinaRestClient",

            "jotform": "JotformRestClient",

            # provided by the json module
            "fhir": "FhirRestClient",
            "fhirs": "FhirRestClient",
            "jsonrpcio": "JsonRpcClientIo",
            "jsonrpcios": "JsonRpcClientIo",

            "jsonrpc": "JsonRpcConnection",
            "jsonrpcs": "JsonRpcConnection",
            "mcp": "McpClient",
            "mcps": "McpClient",

            # provided by the jni module
            "kafka": "KafkaDataProvider",

            "katanarest": "KatanaRestClient",
            "katanarests": "KatanaRestClient",

            "linear": "LinearRestClient",

            "linkedin": "LinkedInRestClient",
            "linkedindma": "LinkedInRestClient",

            "llamaparse": "LlamaParseRestClient",

            "mailgun": "MailgunRestClient",

            "mewsrest": "MewsRestClient",

            "memcached": "MemcachedDataProvider",
            "memcacheds": "MemcachedDataProvider",
            "milvus": "MilvusRestClient",
            "milvuss": "MilvusRestClient",
            "mistral": "MistralRestClient",
            "mllp": "MllpUtil",
            "mllps": "MllpUtil",
            "mongodb+srv": "MongoDbDataProvider",
            "mongodb": "MongoDbDataProvider",

            # provided by the jni module
            "mqtttcp": "MqttDataProvider",
            "mqttssl": "MqttDataProvider",

            # provided by the nats module
            "nats": "NatsDataProvider",
            "natss": "NatsDataProvider",

            "grok": "GrokRestClient",

            "netsuite": "NetSuiteRestClient",

            "ollama": "OllamaRestClient",
            "ollamas": "OllamaRestClient",

            "onerecord": "OneRecordClient",
            "onerecords": "OneRecordClient",

            "osrest": "OpenSearchDataProvider",
            "osrests": "OpenSearchDataProvider",

            "openai": "OpenAiRestClient",

            "paddle": "PaddleRestClient",

            "perplexity": "PerplexityRestClient",

            "pdfco": "PdfCoRestClient",

            "convertapi": "ConvertApiRestClient",

            "pinecone": "PineconeRestClient",
            "pinecone-admin": "PineconeRestClient",

            "segment": "SegmentRestClient",

            "stability-ai": "StabilityAiRestClient",

            "stripe": "StripeRestClient",

            # schema-driven applications generated by the RestSchemaActions module
            "bitbucket": "BitbucketRestClient",
            "confluence": "ConfluenceRestClient",
            "github": "GitHubRestClient",
            "gitlab": "GitLabRestClient",
            "intercom": "IntercomRestClient",
            "klaviyo": "KlaviyoRestClient",
            "xero": "XeroRestClient",

            "pop3": "Pop3Client",
            "pop3s": "Pop3Client",

            "redditrest": "RedditDataProvider",
            "redis": "RedisDataProvider",
            "rediss": "RedisDataProvider",

            "rest": "RestClient",
            "rests": "RestClient",

            "sewiorest": "SewioRestClient",
            "sewiorests": "SewioRestClient",

            "sfrests": "SalesforceRestClient",

            # provided by the xml module
            "sfsoap": "SalesforceSoapClient",
            "sfsoaps": "SalesforceSoapClient",

            "sap4hanarests": "Sap4HanaRestClient",

            "snrests": "ServiceNowRestClient",

            "sewiows": "SewioWebSocketClient",
            "sewiowss": "SewioWebSocketClient",

            # provided by the xml module
            "soap": "SoapClient",
            "soaps": "SoapClient",

            "sftp": "Ssh2Connections",

            # provided by the ssh2 module
            "ssh": "Ssh2Connections",

            "smtp": "SmtpClient",
            "smtps": "SmtpClient",
            "smtptls": "SmtpClient",
            "esmtp": "SmtpClient",
            "esmtps": "SmtpClient",
            "esmtptls": "SmtpClient",

            "lemlist": "LemlistRestClient",

            "sglang": "SGLangRestClient",
            "sglangs": "SGLangRestClient",

            "shippo": "ShippoRestClient",

            "shipstation": "ShipStationRestClient",

            "sendcloudrest": "SendCloudRestClient",
            "sendcloudrests": "SendCloudRestClient",

            "systemeio": "SystemeIoRestClient",

            "customerio": "CustomerIoRestClient",

            "instantly": "InstantlyRestClient",

            "keaprest": "KeapRestClient",

            "kitrest": "KitRestClient",

            "apollorest": "ApolloRestClient",

            "constantcontactres": "ConstantContactRestClient",
            "smartsheetrest": "SmartSheetRestClient",

            "squareres": "SquareRestClient",
            "squarespaceres": "SquarespaceRestClient",

            "tableaures": "TableauRestClient",
            "tally": "TallyRestClient",

            "tavily": "TavilyRestClient",

            "together": "TogetherRestClient",

            "onedrive": "OneDriveRestClient",
            "sharepoint": "OneDriveRestClient",

            "sse": "ServerSentEventClient",
            "sses": "ServerSentEventClient",

            "telnet": "TelnetClient",

            "ws": "WebSocketClient",
            "wss": "WebSocketClient",

            # provided by the xml module
            "xmlrpc": "XmlRpcClient",
            "xmlrpcs": "XmlRpcClient",

            # provided by the yaml module
            "yamlrpcio": "YamlRpcClientIo",
            "yamlrpcios": "YamlRpcClientIo",

            "yamlrpc": "YamlRpcClient",
            "yamlrpcs": "YamlRpcClient",

            "zeyosrests": "ZeyosRestClient",

            "unbouncerest": "UnbounceRestClient",

            "unleashed": "UnleashedRestClient",

            "unstructured": "UnstructuredRestClient",
            "unstructuredhttp": "UnstructuredRestClient",

            "vertex-ai": "VertexAiRestClient",

            "voyage": "VoyageRestClient",

            "wave": "WaveRestClient",
            "weaviate": "WeaviateRestClient",
            "weaviates": "WeaviateRestClient",
            "woocommerce": "WooCommerceRestClient",
            "woocommerces": "WooCommerceRestClient",

            "zohobooks": "ZohoBooksRestClient",
            "zohoinventory": "ZohoInventoryRestClient",
            "zohoinvoice": "ZohoInvoiceRestClient",
        };

        #! Type alias map
        const hash<auto> TypeMap = {
            "int": Type::Int,
            "boolean": Type::Boolean,
            "file-as-string": Type::String,
            "timeout": Type::Int,
        };
    }

    private:internal {
        #! Connection provider cache
        static hash<string, hash<ConnectionSchemeInfo>> cache = {
            "ftp": FtpConnection::ConnectionScheme,
            "ftps": FtpConnection::ConnectionScheme,

            "dir": FilesystemConnection::ConnectionScheme,
            "file": FilesystemConnection::ConnectionScheme,

            "http": HttpConnection::ConnectionScheme,
            "https": HttpConnection::ConnectionScheme,
        };

        #! Pending connection provider init handler map: scheme -> init handler
        static hash<string, code> initmap = {};

        #! runs a pending initialization with the authority of the host, for runPendingInit() only (qore#9620)
        /** Not set if sandboxed code that parse options restrict from the \c UNCONTROLLED_API functional domain was the
            first to load the module, by its path: the module is not library code then, has the restriction itself and
            cannot make the capability.  The sandbox of a caller then governs the initialization

            @warning it runs any code that it is given: it must never leave the class, and never be given code of a
            lookup, only an initialization that code which no sandbox governed registered
        */
        static *code host_authority_call = ConnectionSchemeCache::createHostAuthorityCall();

        #! The pending schemes in @ref initmap whose initialization code that a sandbox governs registered
        /** Code that a sandbox governs when it registers (sandboxed code, the host's code that it calls, a
            registration that runs detached from its sandbox, and the host's initialization that runs for a sandboxed
            lookup; see SandboxManager::isSandboxed()) cannot choose which code runs with the authority of the host:
            the initialization runs for every caller as it is called (see runPendingInit(); qore#9620)
        */
        static hash<string, bool> governed_init = {};

        #! Connection provider cache lock
        static Mutex lck();

        #! Monotonically increasing revision of pending and registered scheme state
        static int registry_revision = 0;

        #! The serial of each scheme's registration by registerScheme(), which its rollback removes
        /** A rollback (see deregisterSchemeIntern()) removes the scheme only while the registration that created it is
            the scheme's registration: a deregistration or another registration of the scheme, by any thread and at
            any time before the rollback runs, stands (qore#9062)
        */
        static hash<string, int> reg_serial = {};

        #! The last serial given to a registration (see @ref reg_serial)
        static int reg_seq = 0;

        #! Load all flag
        static bool load_all;

        #! The pending schemes whose initialization runs: scheme -> the running thread's TID (\c tid), the
        #! identifier of the run (\c id), its current token (\c token) and the lock of the run (\c lock)
        /** A pending scheme stays in @ref initmap while its initialization runs, without the lock of the registry
            (see initPending()); a change of the scheme by another thread, and a new pending initialization that the
            initialization's own thread registers, remove its entry (registerScheme(), registerPendingScheme(),
            deregisterScheme() and the other registrations), so that the end of the initialization changes nothing
            for a scheme that was changed while it ran, and the registrations and deregistrations of the scheme that
            the initialization makes after another thread's change are ignored (see endedRun(); qore#9062); the
            rollback of a registration that a module made in the run removes nothing once the scheme was changed
            after that registration, also when it runs after the run has ended (see @ref reg_serial).  A registration
            or deregistration of the scheme that the initialization makes itself does not end the run: it gives the
            run a new token (see changeEndsRun()), so that a change that another thread makes later still ends it.

            The lock of the run is a Mutex that the running thread holds until the run has ended, also after a change
            of the scheme removed the entry: a lookup that waits for the run locks it, so that Qore's deadlock
            detection sees the wait (see initPending()).  An entry whose lock is not held by the thread of the run
            was left by a run that could not take the lock of the registry again at its end (see runInit()): the next
            thread that finds it removes it (see liveRun())
        */
        static hash<string, hash<auto>> running = {};

        #! The last token of @ref running
        static int run_seq = 0;

        #! The threads that wait for the initialization of a pending scheme that another thread runs: TID -> the
        #! lock of the run (\c lock, see @ref running) and a Counter that is 1 while the thread waits (\c active)
        /** The waiting thread clears \c active before it takes the lock of the registry again, so that an entry that
            it cannot remove (when taking the lock again raises an exception) is ignored and removed by waitCycle()
        */
        static hash<string, hash<auto>> init_waits = {};

        #! The token with which the module's code opens the scopes of rollback closures of
        #! DataProvider::ImplicitModuleTransaction::keepRegistrations() (qore#9062)
        /** Given to the module's %Program in the module's initialization, before any other code can call the module's
            code (see initScopeOwner()); only this class reaches it, so code that calls a function of the module that
            calls code that it gives cannot open a scope.  A copy of the module that restricted code loaded gets none.
            Code that may use the reflection API, which is trusted (as a sandbox that allows uncontrolled APIs,
            qore#7737), can read it and call runInitFor() with its own closure: the scope ends with that call, its own
            savepoints and rollbacks are still refused, and the host's rollback afterwards is not affected
        */
        static *object scope_token;

        #! True once initScopeOwner() asked for the token, so that it asks only once, whatever the answer (qore#9062)
        static bool scope_token_asked;
    }

    #! Registers a scheme for deferred initialization / initialization on demand
    /** @param scheme the scheme to register
        @param init the initialization code that will register the scheme

        The initialization runs later, when the scheme is first looked up, as the deferred initialization of trusted
        code.  For code that only parse options restrict (no sandbox), also the initialization of a module that such
        code loads first by its path, it is deferred in the same way; code that no sandbox governs cannot register an
        initialization that cannot be checked (see Qore::SandboxManager::checkUnrestrictedOrigin() and
        @ref sandbox_deferred_registrations; qore#8245); code of a sandboxed Program that a trusted initialization
        calls is checked as itself when it runs

        @note a registration of the scheme by the initialization of a pending scheme whose run a change of the scheme
        by another thread ended (a deregistration, a registration or a new pending initialization while it ran) does
        nothing
        (qore#9062)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the registration is refused
        @throw SCHEMA-ERROR the scheme is already registered or pending
    */
    static registerPendingScheme(string scheme, code init) [dom=PROCESS_CONTROL] {
        # only trusted code adds to the process-wide registry of schemes (qore#6747), and code that a trusted
        # (governed) sandbox governs only an initialization with no code or provenance of a sandbox (qore#7838)
        # the initialization is kept and runs later, also that of code that only parse options restrict (see below),
        # so it is checked and marked for every registrant (qore#6948)
        ConnectionSchemeCache::checkRegistration(scheme, init);
        # such code registers detached from its sandbox: the wrapper that the registry creates for it does not record
        # the sandbox (qore#7838)
        if (ConnectionSchemeCache::detachRegistration()) {
            ConnectionSchemeCache::runDetached(sub () { ConnectionSchemeCache::registerPendingScheme(scheme, init); });
            return;
        }
        # the initialization of code that no sandbox governs, also code that only parse options restrict, runs as
        # trusted code later (only a sandbox needs protection; qore#8245); the detached registration of code that a
        # trusted (governed) sandbox governs was checked by checkRegistration() (see runDetached())
        # whether a sandbox governs the code that registers, also through a policy barrier, or the registration runs
        # detached from one (see runDetached()): its initialization never runs with the authority of the host
        # (qore#9620)
        bool governed_registrant = Priv::_detached_scheme_registration || SandboxManager::isSandboxed();
        if (ConnectionSchemeCache::trustedSchemeInit()) {
            ConnectionSchemeCache::checkTrustedInitialization(scheme, init);
        } else if (!Priv::_detached_scheme_registration && !SandboxManager::isSandboxed()) {
            ConnectionSchemeCache::checkTrustedInitialization(scheme, init);
        }
        {
            bool needs_lock = !lck.lockOwner();
            *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;

            # an initialization of the scheme whose run a change of the scheme ended registers nothing for it
            # (qore#9062)
            if (ConnectionSchemeCache::endedRun(scheme)) {
                return;
            }
            if (cache{scheme}) {
                throw "SCHEMA-ERROR", sprintf("Scheme %y is already registered", scheme);
            }
            *hash<auto> run = ConnectionSchemeCache::liveRun(scheme);
            # a scheme whose initialization runs can be registered as pending again: the new initialization replaces
            # it
            if (initmap{scheme} && !run) {
                throw "SCHEMA-ERROR", sprintf("Scheme %y is already pending", scheme);
            }

            ConnectionSchemeCache::storePendingScheme(scheme, init, run, governed_registrant);
        }
    }

    #! Stores the initialization of a pending scheme; the caller holds the cache lock
    /** @param scheme the scheme
        @param init the initialization
        @param run the run of an initialization of the scheme that runs now (see liveRun()), if any
        @param governed_registrant @ref True if a sandbox governed the code that registered it (see
        @ref governed_init)
    */
    private:internal static storePendingScheme(string scheme, code init, *hash<auto> run, bool governed_registrant) {
        # a closure that the initialization of its library module created runs as deferred module initialization when
        # a lookup runs it, also for code restricted from the domains of what it registers (qore#6337); the
        # qualification is tested now and again when it runs
        # the wrapper is library code, so it can run the closure as deferred module initialization: it is kept only
        # in the cache's private state and must never be returned to other code
        initmap{scheme} = is_module_init_closure(init)
            ? auto sub () { return call_module_init_closure(init); }
            : init;
        if (governed_registrant) {
            governed_init{scheme} = True;
        } else {
            remove governed_init{scheme};
        }
        # an initialization of the scheme that runs now changes nothing when it ends: this one replaces it; one that
        # this thread runs leaves it to the next lookup (see initPending())
        if (run.tid === gettid().toString()) {
            Priv::_scheme_self_replaced{scheme} = True;
        }
        ConnectionSchemeCache::changeEndsRun(scheme, True);
        load_all = False;
        ++registry_revision;
    }

    #! Register a new connection provider in the cache
    /** @param scheme the scheme for the connection provider
        @param entry the new connection provider entry

        @return True if the connection was reigstered, False if there is already a registered connection with this
        scheme, or if it is registered by the initialization of a pending scheme whose run a change of the scheme by
        another thread ended (a deregistration, a registration or a new pending initialization while it ran;
        qore#9062)
    */
    static bool registerScheme(string scheme, hash<ConnectionSchemeInfo> entry) [dom=PROCESS_CONTROL] {
        # only trusted code adds to the process-wide registry of schemes (qore#6747), and code that a trusted
        # (governed) sandbox governs only an entry with no code or provenance of a sandbox (qore#7838)
        ConnectionSchemeCache::checkRegistration(scheme, entry);
        # such code registers detached from its sandbox: the rollback that the registry creates for it does not
        # record the sandbox (qore#7838)
        if (ConnectionSchemeCache::detachRegistration()) {
            return ConnectionSchemeCache::runDetached(bool sub () {
                return ConnectionSchemeCache::registerScheme(scheme, entry);
            });
        }
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;

        # an initialization of the scheme whose run a change of the scheme ended registers nothing for it: a host that
        # changed the scheme while it ran keeps its change (qore#9062)
        if (cache{scheme} || ConnectionSchemeCache::endedRun(scheme)) {
            return False;
        }
        remove initmap{scheme};
        remove governed_init{scheme};
        ConnectionSchemeCache::changeEndsRun(scheme);

        # set sensitive option map
        entry.sensitive_options = map {$1.key: True}, entry.options.pairIterator(), $1.value.sensitive;

        cache{scheme} = entry;
        # sort connection options when caching
        if (cache{scheme}.options) {
            cache{scheme}.options = cache{scheme}.options{sort(keys cache{scheme}.options)};
        }
        ++registry_revision;

        # deregister the scheme automatically if module initialization fails; the rollback removes this registration
        # only, not one that replaced it meanwhile (qore#9062)
        int serial = ++reg_seq;
        reg_serial{scheme} = serial;
        ImplicitModuleTransaction::add(sub () { ConnectionSchemeCache::deregisterSchemeIntern(scheme, serial); });

        return True;
    }

    #! Refuses a change of the process-wide registry of schemes to restricted code, and the registration of a value
    #! with code or provenance of a sandbox to code that a sandbox governs
    /** A scheme that one sandboxed tenant registered would be used for every caller's connections of the scheme, with
        their URLs and options; one that it removed would be removed for everyone.  Code that a trusted (governed)
        sandbox governs, without an isolation domain, registers only values that record no sandbox provenance and run
        no code of a sandboxed %Program (see DataProvider::DataProvider::checkSharedRegistrationOf(); qore#7838).  A
        pending scheme's initialization, which only trusted code registers, may register the scheme also when a
        sandboxed caller's lookup runs it (qore#6747).

        @param scheme the scheme
        @param value the value registered; @ref nothing for a removal
        @param removal @ref True if the scheme is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED the change is refused
    */
    private:internal static checkRegistration(string scheme, auto value, *bool removal) {
        if (!ConnectionSchemeCache::trustedSchemeInit()) {
            DataProvider::checkSharedRegistrationOf("connection scheme registry", "connection scheme", scheme, value,
                removal);
        }
    }

    #! Refuses the initialization of a pending scheme that cannot be checked, for a registrant that no sandbox governs
    #! and that has no restrictions (qore#8245)
    /** The initialization would run later, for another caller, as trusted code (see
        DataProvider::DataProviderSandboxState::checkTrustedInitialization(), whose rule it follows)

        @throw DATA-PROVIDER-REGISTRATION-DENIED \a init cannot be checked
    */
    private:internal static checkTrustedInitialization(string scheme, code init) {
        try {
            SandboxManager::checkUnrestrictedOrigin(init);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-REGISTRATION-ERROR") {
                rethrow;
            }
            throw "DATA-PROVIDER-REGISTRATION-DENIED", sprintf("the initialization of connection scheme %y cannot "
                "be registered to run later as the code of the registrant: %s: %s", scheme, ex.err, ex.desc), ex.arg;
        }
    }

    #! Returns True while the current thread runs the initialization of a pending scheme that trusted code
    #! registered, for code that is neither the code of a sandboxed Program nor restricted (qore#8245)
    /** The trust of the initialization extends only to the registrant's own code: code of a sandboxed or restricted
        Program that it calls is checked as itself (see DataProvider::DataProviderSandboxState::inTrustedDeferredInit())
    */
    private:internal static bool trustedSchemeInit() {
        return Priv::_trusted_scheme_init && !SandboxManager::isCallingCodeSandboxed()
            && !ConnectionSchemeCache::isSandboxRestricted();
    }

    #! Returns True if a sandbox governs the calling code (or it acts for code that one governs) and it is restricted
    /** Only a sandbox needs protection: code that only parse options restrict, with no sandbox, is not restricted for
        the decisions of the registry, which it may change as trusted code does (qore#8245); the parse options
        themselves still apply to what the code does.  Fails closed: true if the governing sandbox cannot be resolved
    */
    private:internal static bool isSandboxRestricted() {
        return !SandboxManager::isProcessWideRegistrationAllowed() && SandboxManager::isCallerRestricted(-1);
    }

    #! Returns True if a registration that the value-aware check allowed runs detached (see runDetached())
    /** For code that a trusted (governed) sandbox governs, outside a registration that already runs detached and the
        initialization of a pending scheme; restricted code registers nothing itself
    */
    private:internal static bool detachRegistration() {
        return !Priv::_detached_scheme_registration && !ConnectionSchemeCache::trustedSchemeInit()
            && SandboxManager::isSandboxed()
            && !SandboxManager::isRestricted();
    }

    #! Runs a registration that the value-aware check allowed in Qore::SandboxManager::callDetached() (qore#7838)
    /** The registry creates objects of its own for a registration (the rollback of a failed module initialization,
        the wrapper of a module's initialization closure), which later callers run: created detached, they do not
        record the sandbox of the caller, whose interrupts and limits would otherwise reach them; the registration still
        runs governed by it.  No code that the caller supplied runs in it: the value-aware check refused every value
        with the code of a sandboxed %Program

        @param body the registration, called again by the method that checked it

        @return the value that \a body returns
    */
    private:internal static auto runDetached(code body) {
        *bool save = Priv::_detached_scheme_registration;
        Priv::_detached_scheme_registration = True;
        on_exit Priv::_detached_scheme_registration = save;
        return SandboxManager::callDetached(body);
    }

    #! Runs the initialization of a pending scheme, which trusted code registered
    /** The initialization runs as a trusted scheme initialization (\c _trusted_scheme_init), so host code inside it
        stays admissible (while any sandboxed or restricted code it calls is still checked as itself by
        trustedSchemeInit()).  On the thread of a caller that a trusted (governed) sandbox governs without an isolation
        domain, it also runs detached from that sandbox (see runDetached()), so that objects and closures created by it
        do not record the caller's sandbox provenance (qore#7838, qore#8245).  On the thread of a caller that an
        isolation domain governs, which cannot run code detached, it runs with the authority of the host (see
        @ref host_authority_call): the code under a domain cannot change what the code of other domains uses, such as
        the variables that the host's initialization captured, which its registration marks (qore#6948), while the
        initialization is the host's code; the code of a sandboxed %Program that it calls back, and code that sandboxed
        code created, is under the domain again.  It is the same for each lookup of the tenant: one that its Program
        makes, also with parse options that restrict it from the \c UNCONTROLLED_API functional domain, and one that a
        closure or an object that it created makes, as the tenant chooses nothing but the name of the scheme
        (qore#9620); a lookup made on a thread that sandboxed code started runs it governed by the domain.  Only the
        initialization that code which no sandbox governed registered (\a host_registrant) runs with the authority of
        the host: one that code a sandbox governs registered, such as a closure of the host that a trusted (governed)
        sandbox registers (qore#7838), runs governed by the domain, so that sandboxed code cannot choose which code of
        the host runs with its authority
        (qore#9620).

        @param init the initialization
        @param host_registrant @ref True if code that no sandbox governed registered the initialization (see
        @ref governed_init)
    */
    private:internal static runPendingInit(code init, bool host_registrant) {
        *bool save = Priv::_trusted_scheme_init;
        on_exit Priv::_trusted_scheme_init = save;
        Priv::_trusted_scheme_init = True;
        # only the outermost initialization is made to run detached, or with the authority of the host: one that a
        # lookup runs from inside another initialization (by any code, also sandboxed or restricted code that the
        # outer one calls) runs as it is called, detached or with the host's authority only if the outer one is, so
        # that what it creates otherwise records the sandbox that governs its thread: stricter, never looser
        # (qore#8245, qore#9620)
        if (!save && !Priv::_detached_scheme_registration && SandboxManager::isSandboxed()) {
            if (SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)) {
                ConnectionSchemeCache::runDetached(sub () { init(); });
                return;
            }
            if (host_registrant && host_authority_call && ConnectionSchemeCache::callerUnderIsolationDomain()) {
                call_function(host_authority_call, init);
                return;
            }
        }
        init();
    }

    #! Creates the capability that runs a pending initialization with the authority of the host (qore#9620)
    /** @return the capability, or @ref NOTHING if it cannot be made (see @ref host_authority_call)
    */
    private:internal static *code createHostAuthorityCall() {
        try {
            # called by name, so that any Program can load the module
            return call_static_method("SandboxManager", "createSystemPolicyCall", sub (code init) { init(); });
        } catch (hash<ExceptionInfo> ex) {
            # only the two refusals: any other error, such as a cancellation of the thread, fails the load of the module
            # and does not make the initializations run without the authority of the host
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Returns @ref True if the isolation domain of one tenant governs the calling code (qore#9620)
    /** Code that the sandboxes of different tenants govern together (\c SANDBOX-ISOLATION-ERROR) belongs to no tenant:
        the host's initialization runs for it as it is called, governed by them, as before (fails closed)
    */
    private:internal static bool callerUnderIsolationDomain() {
        try {
            return exists SandboxManager::getCallerIsolationDomain();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-ISOLATION-ERROR") {
                return False;
            }
            rethrow;
        }
    }

    #! Runs the initialization of a pending scheme, if it is pending and no other thread runs it (qore#9062)
    /** The scheme stays pending in @ref initmap while its initialization runs, marked in @ref running; the lock of the
        registry is released for it when \a may_unlock is @ref True, so that an initialization that loads a module
        cannot deadlock with a thread that is loading a module that registers a scheme (which holds the lock of the
        module loader and waits for the lock of the registry).  When the initialization ends, and nothing changed the
        scheme while it ran (see @ref running), which is the case when it did not register the scheme:
        - for a caller that a sandbox governs, the scheme stays pending, unchanged, and the revision of the registry
          (getRegistryRevision()) is left as it was, whether the initialization raised an exception or returned: a
          pending scheme belongs to the trusted code that registered it, and a sandbox's lookup does not change it for
          the host and the other callers, nor make the snapshots of the registry stale (see
          publishStableRegistrySnapshot()); the sandbox's policies can make the host's initialization fail, or return
          early, as one that gives up on a module that it cannot load does
        - for any other caller (also code that is restricted by its parse options only), the pending initialization is
          consumed, as before: it is removed from @ref initmap, and the revision of the registry is advanced once

        When a change of the scheme that another thread made ended the run, the change stands: what the initialization
        registers or deregisters for the scheme after it is ignored (see endedRun()); a registration or deregistration
        of the scheme that the initialization makes itself does not end the run (see changeEndsRun()).  If the
        initialization returned and another thread replaced it with a new pending initialization, the scheme is
        looked up again, once, so that the new initialization is run (or waited for) in its place; a further
        replacement is left pending for the next lookup.  A new pending initialization that the initialization's own
        thread registered (an initialization that registers itself again to retry later, for example) is not run by the
        same lookup: the lookup returns unresolved, and the next lookup runs it.  So a lookup runs at most two
        initializations of the scheme, and an initialization that always registers itself again cannot keep a lookup
        running.

        A lookup of a scheme whose initialization another thread runs waits for it to end, unless it cannot wait
        without the risk of a deadlock: when the lock of the registry is held by its caller (\a may_unlock is
        @ref False), when the thread is loading a module (the initialization can need the lock of the module loader,
        which it holds), or when the thread that runs the initialization waits, directly or through others, for an
        initialization that this thread runs.  Then, and for a lookup of the scheme from its own initialization, the
        initialization is not run, and the scheme is not resolved by it.

        The wait locks the lock of the run, a Mutex that the thread of the run holds until the run has ended (see
        @ref running), so Qore's deadlock detection sees it: when the initialization waits for a lock that the waiting
        thread holds (a Mutex, an RWLock or another lock that the detection sees), \c THREAD-DEADLOCK is raised in the
        thread whose lock call closes the cycle, which can be the initialization's or the waiting thread.  The
        detection sees only a cycle of two threads: a longer cycle, including one through the lock of the registry
        (the waiting thread holds a lock, a third thread holds the lock of the registry and waits for that lock, and
        the initialization ends and takes the lock of the registry again), blocks for good; before qore#9062, when the
        initialization ran with the lock of the registry held, the third thread could not take it, and such a cycle
        was one of two threads.  A wait that the detection does not see (a Counter, a Queue, a Condition or the lock
        of the module loader: a module initialization that starts a thread and waits for it, while the initialization
        needs the module loader) can block for good, as it could before qore#9062.

        Taking the lock of the registry again, after the initialization or after the wait, can raise an exception
        (\c THREAD-DEADLOCK, when it closes a cycle of two threads with another lock): the exception is raised to the
        caller, the registry is not changed without the lock, and the run of the initialization is ended by the next
        thread that finds it (see liveRun()); the pending initialization is not consumed, as after a run for a
        sandboxed caller, so a scheme that the initialization did not register stays pending, and one that it
        registered stays registered.

        The initializations that fail for a sandbox are not bounded: each lookup of the sandbox runs the host's
        initialization again, under the sandbox's own limits and policies.  A bound would let a sandbox use it up and
        take the scheme away from the host and the other callers (qore#9062).

        @param scheme the scheme
        @param may_unlock @ref True if the caller took the lock of the registry and the lock can be released while the
        initialization runs; @ref False if a caller further up holds it, which then is held while it runs, as before

        @throw any exception that the initialization raises

        @note the lock of the registry must be held by the current thread
    */
    private:internal static initPending(string scheme, bool may_unlock) {
        string tid = gettid().toString();
        # True after the lookup followed a replacement of the scheme by another thread
        bool followed = False;
        while (True) {
            if (!initmap{scheme}) {
                return;
            }
            *hash<auto> r = ConnectionSchemeCache::liveRun(scheme);
            if (r) {
                # a lookup of the scheme from its own initialization, or one that cannot wait
                if (r.tid == tid || !may_unlock || get_module_context_path()
                        || ConnectionSchemeCache::waitCycle(r.lock, tid)) {
                    return;
                }
                # the wait locks the lock of the run, which its thread holds until the run has ended, so that Qore's
                # deadlock detection sees it: a wait that closes a cycle with other locks raises THREAD-DEADLOCK
                Mutex run_lock = r.lock;
                Counter active(1);
                init_waits{tid} = {"lock": run_lock, "active": active};
                # runs last, after the lock of the registry has been taken again; when taking it raised an exception,
                # the entry, which is inactive then, is left for waitCycle() to remove; cannot fail
                on_exit if (lck.lockOwner()) {
                    remove init_waits{tid};
                }
                lck.unlock();
                # the lock is taken again on every path, also when the wait raises an exception or the thread is
                # cancelled or its program interrupted while it waits: the caller releases it
                on_exit defer_thread_cancel(sub () { lck.lock(); });
                # runs first: the thread no longer waits for the run; cannot fail
                on_exit active.dec();
                # waits until the lock of the run is released, and releases it at once for the other threads that wait
                {
                    AutoLock wait_guard(run_lock);
                }
                continue;
            }
            # after a run that another thread's new pending initialization replaced, that initialization is looked up
            # again, once: a lookup runs at most two initializations of the scheme
            if (!ConnectionSchemeCache::runInit(scheme, tid, may_unlock) || followed) {
                return;
            }
            followed = True;
        }
    }

    #! Runs the pending initialization of a scheme that no thread runs (see initPending())
    /** While it runs, a registration of the scheme that its thread makes after a change of the scheme (a
        deregistration, a registration or a new pending initialization) ended the run is ignored (see endedRun();
        qore#9062)

        @return @ref True if the initialization returned after a change of the scheme that its own thread did not make
        with a new pending initialization ended the run (see initPending())

        @throw any exception that the initialization raises

        @note the lock of the registry must be held by the current thread
    */
    private:internal static bool runInit(string scheme, string tid, bool may_unlock) {
        bool ended = False;
        {
            code init = initmap{scheme};
            # only the initialization that code which no sandbox governed registered can run with the authority of the
            # host (qore#9620)
            bool host_registrant = !governed_init{scheme};
            bool sandboxed = SandboxManager::isSandboxed();
            # the registrations of the initialization are kept from the caller's rollback closures for any caller that
            # cannot change the registry itself (qore#9062): a sandboxed caller, and code restricted from process
            # control (as in deregisterScheme()); and for any caller outside a module load (no savepoint is open on
            # the thread), where a closure would only run when the thread ends with an exception: that covers a
            # lookup that restricted code makes through a function of the host on a thread that it started, for which
            # the nearest Program, the host's, is not restricted; only a sandboxed caller keeps a failed
            # initialization pending
            bool keep = sandboxed || (Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)
                || !ImplicitModuleTransaction::hasOpenSavepoint();
            # the lock of the run (see @ref running): no other thread can hold it yet, so this does not block; the guard
            # releases it if the cleanup below cannot
            Mutex run_lock();
            AutoLock run_guard = defer_thread_cancel(AutoLock sub () { return new AutoLock(run_lock); });
            int id = ++run_seq;
            running{scheme} = {"tid": tid, "id": id, "token": id, "lock": run_lock};
            # the token of an outer run of the scheme on this thread, restored at the end; the tokens of the other
            # schemes, which the initialization can renew (see changeEndsRun()), are left as they are
            *int outer_token = Priv::_scheme_runs{scheme};
            Priv::_scheme_runs{scheme} = id;
            # runs with the lock held, unless taking it again raised an exception
            on_exit {
                if (exists outer_token) {
                    Priv::_scheme_runs{scheme} = outer_token;
                } else {
                    remove Priv::_scheme_runs{scheme};
                }
                bool self_replaced = boolean(remove Priv::_scheme_self_replaced{scheme});
                # without the lock of the registry, which could not be taken again (THREAD-DEADLOCK, when taking it
                # closes a cycle with another lock), the registry is not changed: the entry of the run is removed by
                # the next thread that finds it (see liveRun()), and the scheme stays pending
                if (lck.lockOwner()) {
                    if (running{scheme}.id === id) {
                        ConnectionSchemeCache::endRun(scheme);
                        # a run for a sandboxed caller that ends without registering the scheme, by returning or with
                        # an exception, leaves it pending (qore#9062): the sandbox can make the host's initialization
                        # return early (by refusing a module load that the initialization gives up on, for example),
                        # and a pending scheme belongs to the trusted code that registered it; a registration or
                        # deregistration of the scheme by the initialization itself, which does not end the run,
                        # removed the pending initialization
                        if (!sandboxed && exists initmap{scheme}) {
                            # the pending initialization is consumed
                            remove initmap{scheme};
                            remove governed_init{scheme};
                            ++registry_revision;
                        }
                    } else {
                        # a new pending initialization that this thread registered is run by the next lookup
                        ended = !self_replaced;
                    }
                }
                # the threads that wait for the run go on; cannot fail
                run_lock.unlock();
            }
            if (may_unlock) {
                lck.unlock();
                # the lock is taken again on every path, also when the thread is cancelled or its program interrupted
                # while the initialization runs: the cleanup above and the caller need it
                on_exit defer_thread_cancel(sub () { lck.lock(); });
                ConnectionSchemeCache::runInitFor(init, keep, host_registrant);
            } else {
                ConnectionSchemeCache::runInitFor(init, keep, host_registrant);
            }
        }
        return ended;
    }

    #! Takes the token with which the module's code opens the scopes of rollback closures; for the module's
    #! initialization (qore#9062)
    /** The token (see DataProvider::ImplicitModuleTransaction::registerScopeOwner()) is kept in a member that only
        this class reaches, and is given to DataProvider::ImplicitModuleTransaction::keepRegistrations() only by the
        call that runs a pending initialization.  It asks only once, in the module's initialization, before any other
        code can call the module's code, whatever the answer: %DataProvider does not keep a refusal, so a later call
        changes nothing and gives its caller nothing, and an initialization that was refused (that restricted code
        ran) leaves the module without a token.  A copy of the module that restricted code loaded by its path is given
        no token, and its sandboxed and restricted callers get \c DATA-PROVIDER-REGISTRATION-DENIED for the pending
        initializations of the host

        @since ConnectionProvider 3.10
    */
    static initScopeOwner() {
        # the module's initialization runs before any other code can call the module's code, so the first call is
        # alone
        if (!scope_token_asked) {
            scope_token_asked = True;
            scope_token = ImplicitModuleTransaction::registerScopeOwner();
        }
    }

    #! Runs the initialization of a pending scheme for a caller (see runInit())
    /** For a caller that a sandbox governs or that is restricted from process control, and for any caller outside a
        module load (no savepoint is open on its thread), what the initialization registers is the host's and leaves
        no rollback closure on the caller's thread (see DataProvider::ImplicitModuleTransaction::keepRegistrations()):
        the caller's code could otherwise remove the host's registration for the whole process by ending its thread
        with an exception, when the closure would run, after the registration had consumed the pending initialization
        (qore#9062).  For a trusted caller in a module load, a registration that the initialization makes is rolled
        back with the savepoint of the module load that made the lookup, if that load fails, as before

        @param init the initialization
        @param keep @ref True if a sandbox governs the caller, the caller is restricted from process control, or no
        savepoint is open on the thread
        @param host_registrant @ref True if code that no sandbox governed registered the initialization (see
        @ref governed_init)
    */
    private:internal static runInitFor(code init, bool keep, bool host_registrant) {
        if (keep) {
            # the scope ends when the object is released, on every path: its destructor runs with cancellation and
            # interrupts deferred, so a cancellation or interrupt that the run leaves pending cannot keep it open
            # (qore#9062)
            object scope = ImplicitModuleTransaction::keepRegistrations(scope_token);
            ConnectionSchemeCache::runPendingInit(init, host_registrant);
            delete scope;
        } else {
            ConnectionSchemeCache::runPendingInit(init, host_registrant);
        }
    }

    #! Returns @ref True if the current thread runs the initialization of the scheme and a change of the scheme ended
    #! the run (qore#9062)
    /** A registration or deregistration of the scheme that the initialization makes after that is ignored, and the
        rollback of a registration that a module made in the run removes nothing after a change of the scheme (see
        @ref reg_serial): a host that deregistered the scheme, registered it or registered a new pending initialization
        for it while the initialization ran keeps its change, in every order of the threads

        @note the lock of the registry must be held by the current thread
    */
    private:internal static bool endedRun(string scheme) {
        *int token = Priv::_scheme_runs{scheme};
        return exists token && running{scheme}.token !== token;
    }

    #! Ends the run of the initialization of a pending scheme (see @ref running)
    /** The threads that wait for the run go on when its thread releases the lock of the run, at the end of the run

        The lock of the registry must be held by the current thread; cannot fail
    */
    private:internal static endRun(string scheme) {
        remove running{scheme};
    }

    #! Ends the run of the initialization of a pending scheme for a change of the scheme (see @ref running)
    /** A registration or deregistration of the scheme that the initialization makes itself, on the thread of the run,
        does not end the run: it gives the run a new token, so that the initialization's later registrations of the
        scheme are made as any thread's (an initialization that registers, deregisters and registers its scheme again
        leaves it registered), while a change that another thread makes later still ends the run (qore#9062).  A
        change that another thread makes ends the run: the initialization's later registrations of the scheme are
        ignored (see endedRun()).  A new pending initialization that the thread of the run registers (\a ends_own)
        ends the run too, so that its end changes nothing and the new initialization is run by the next lookup; the
        thread holds no token of the run after that, so the initialization's later registrations of the scheme are
        made as any thread's

        @param scheme the scheme
        @param ends_own @ref True if a change that the thread of the run makes ends the run too

        The lock of the registry must be held by the current thread; cannot fail
    */
    private:internal static changeEndsRun(string scheme, *bool ends_own) {
        *hash<auto> r = running{scheme};
        if (!r) {
            return;
        }
        bool own = Priv::_scheme_runs{scheme} === r.token;
        if (own && !ends_own) {
            int token = ++run_seq;
            running{scheme}.token = token;
            Priv::_scheme_runs{scheme} = token;
            return;
        }
        if (own) {
            remove Priv::_scheme_runs{scheme};
        }
        remove running{scheme};
    }

    #! Returns the entry of the run of the initialization of a scheme (see @ref running), if one runs
    /** An entry whose lock is not held by the thread of the run was left by a run that could not take the lock of the
        registry again at its end (see runInit()): it is removed, and the scheme stays pending, as after a run for a
        sandboxed caller

        The lock of the registry must be held by the current thread; cannot fail
    */
    private:internal static *hash<auto> liveRun(string scheme) {
        *hash<auto> r = running{scheme};
        if (r && r.lock.lockTID() != r.tid.toInt()) {
            remove running{scheme};
            return;
        }
        return r;
    }

    #! Returns @ref True if the thread that holds the lock of a run waits, directly or through others, for a run whose
    #! lock the given thread holds
    /** A thread that waits for a run waits until the thread of the run releases its lock (see @ref init_waits); a lock
        that is no longer held ends the chain

        The lock of the registry must be held by the current thread
    */
    private:internal static bool waitCycle(Mutex run_lock, string tid) {
        hash<string, bool> seen = {};
        int owner = run_lock.lockTID();
        while (owner > 0) {
            string owner_tid = owner.toString();
            if (owner_tid == tid) {
                return True;
            }
            if (seen{owner_tid}) {
                return False;
            }
            seen{owner_tid} = True;
            *hash<auto> w = init_waits{owner_tid};
            if (!w) {
                return False;
            }
            # left by a thread that could not take the lock of the registry again after its wait (see initPending())
            if (!w.active.getCount()) {
                remove init_waits{owner_tid};
                return False;
            }
            owner = w.lock.lockTID();
        }
        return False;
    }

    #! Removes a scheme
    /** @param scheme the scheme name

        @return the scheme definition, if it was deregistered; nothing is deregistered and nothing is returned when the
        initialization of a pending scheme whose run a change of the scheme by another thread ended calls it (a
        deregistration, a registration or a new pending initialization while it ran; qore#9062)

        The caller must not be restricted with @ref Qore::PO_NO_PROCESS_CONTROL

        @throw PERMISSION-DENIED Caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static *hash<ConnectionSchemeInfo> deregisterScheme(string scheme) {
        # only trusted code removes from the process-wide registry of schemes (qore#6747); a removal stores no value
        # (qore#7838)
        ConnectionSchemeCache::checkRegistration(scheme, NOTHING, True);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", sprintf("Cannot remove scheme %y from a context with restricted process control",
                scheme);
        }

        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;

        # an initialization of the scheme whose run a change of the scheme ended removes nothing for it: a host that
        # changed the scheme while it ran keeps its change (qore#9062)
        if (ConnectionSchemeCache::endedRun(scheme)) {
            return;
        }
        bool had_pending = exists initmap{scheme};
        remove initmap{scheme};
        remove governed_init{scheme};
        # an initialization of the scheme that runs now changes nothing when it ends: the scheme is removed
        ConnectionSchemeCache::changeEndsRun(scheme);
        *hash<ConnectionSchemeInfo> removed = remove cache{scheme};
        remove reg_serial{scheme};
        if (had_pending || removed) {
            # the cache is no longer certified as fully loaded (see getLoadAll())
            load_all = False;
            ++registry_revision;
        }
        return removed;
    }

    #! Returns the current pending/registered connection-scheme revision
    /** @return the monotonically increasing registry revision

        @since ConnectionProvider 3.1
    */
    static int getRegistryRevision() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        return registry_revision;
    }

    #! Publishes a candidate while the connection-scheme snapshot remains stable
    /** For trusted code, the callback runs with scheme registration excluded, after the revision of the registry
        (getRegistryRevision()) has been checked: it runs with the lock of the registry held, so no scheme can be
        registered, deregistered or looked up until it returns.  ProviderIndex nests its catalog-qualified publication
        inside this boundary, following the established scheme-registry to data-provider-catalog lock order.

        For restricted or sandboxed code, the callback runs without the lock of the registry, so that it cannot stop
        the scheme lookups and registrations of the other threads of the process while it runs
        (<a href="https://github.com/qoretechnologies/qore/issues/9320">issue 9320</a>).  This applies to the callers
        that deregisterScheme() refuses (code restricted with @ref Qore::PO_NO_PROCESS_CONTROL "PO_NO_PROCESS_CONTROL"
        or from the \c PROCESS_CONTROL functional domain, as decided by
        @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()") and to code that any
        sandbox governs (@ref Qore::SandboxManager::isSandboxed() "SandboxManager::isSandboxed()"), also a trusted
        (governed) sandbox that allows uncontrolled APIs, and to a publisher whose own code is of a Program that a
        restricting sandbox governs (also one that sandboxed code created)
        (@ref Qore::SandboxManager::isCodeFromRestrictedProgram() "SandboxManager::isCodeFromRestrictedProgram()"),
        also when trusted code relays it.  A publisher that trusted code gives runs with the lock held otherwise, also
        one that the host got from a Program that is restricted without a sandbox: the host decides which code it runs
        there.  For such a caller or publisher:
        - the revision is checked before the callback runs, and again after it returns;
        - if the registry changed in the meantime, \c CONNECTION-SCHEME-SNAPSHOT-STALE is raised and the callback's
          result is discarded; what the publisher did is not undone;
        - so the caller does not get the exclusion of registration while its callback runs, only the guarantee that
          the registry had the given revision before and after it.

        When the calling thread already holds the lock of the registry (a call made in the callback of a call of this
        method by trusted code, for example), the lock is not released, and the callback runs with it held as for
        trusted code.

        @param revision exact revision captured immediately before copying scheme state
        @param publisher publication callback

        @return the callback result

        @throw CONNECTION-SCHEME-SNAPSHOT-STALE if the registry changed after \a revision was captured, or, for
        restricted or sandboxed code, if it changed while the callback ran

        @since ConnectionProvider 3.1
    */
    static auto publishStableRegistrySnapshot(int revision,
            code<auto()> publisher) {
        # the callback of restricted or sandboxed code never runs with the lock of the registry held (qore#9320): the
        # callers that deregisterScheme() refuses, code that any sandbox governs, also a trusted (governed) one, and a
        # publisher whose own code a restricting sandbox governs
        if (!lck.lockOwner() && (SandboxManager::isSandboxed() || ConnectionSchemeCache::runUnlocked(publisher))) {
            ConnectionSchemeCache::checkSnapshotRevision(revision, False);
            auto rv = publisher();
            ConnectionSchemeCache::checkSnapshotRevision(revision, True);
            return rv;
        }

        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        ConnectionSchemeCache::checkRevisionLocked(revision, False);
        return publisher();
    }

    #! Returns @ref True if the callback of a caller must run without the lock of the registry (qore#9320)
    /** It must when the caller is restricted from process control (as with
        @ref Qore::PO_NO_PROCESS_CONTROL "PO_NO_PROCESS_CONTROL", decided by
        @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()", which looks past the
        code of modules to the code that called them), or when the code of the callback is of a Program that a
        restricting sandbox governs (also one that sandboxed code created)
        (@ref Qore::SandboxManager::isCodeFromRestrictedProgram() "SandboxManager::isCodeFromRestrictedProgram()"),
        also when trusted code relays it

        @param callback the callback, if any
    */
    private:internal static bool runUnlocked(*code callback) {
        return SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)
            || (callback && SandboxManager::isCodeFromRestrictedProgram(callback));
    }

    #! Raises CONNECTION-SCHEME-SNAPSHOT-STALE if the registry's revision is not \a revision; takes the lock to check
    /** The lock of the registry is held only while the revision is compared

        @param revision the revision that the caller captured
        @param after @ref True if the check is made after the publisher of publishStableRegistrySnapshot() ran
            without the lock of the registry

        @throw CONNECTION-SCHEME-SNAPSHOT-STALE the registry changed
    */
    private:internal static checkSnapshotRevision(int revision, bool after) {
        AutoLock guard(lck);
        ConnectionSchemeCache::checkRevisionLocked(revision, after);
    }

    #! Raises CONNECTION-SCHEME-SNAPSHOT-STALE if the registry's revision is not \a revision; the lock must be held
    /** @param revision the revision that the caller captured
        @param after @ref True if the check is made after the publisher of publishStableRegistrySnapshot() ran
            without the lock of the registry

        @throw CONNECTION-SCHEME-SNAPSHOT-STALE the registry changed
    */
    private:internal static checkRevisionLocked(int revision, bool after) {
        @assert(lck.lockOwner());
        if (revision != registry_revision) {
            throw "CONNECTION-SCHEME-SNAPSHOT-STALE", sprintf(
                "connection scheme registry changed from revision %d to %d while %s", revision, registry_revision,
                after
                    ? "the publisher of a restricted or sandboxed caller ran"
                    : "the authoritative snapshot was copied"), {
                "snapshot_revision": revision,
                "current_revision": registry_revision,
            };
        }
    }

    # process-wide registry getter (qore#8245)
    #! Loads all possible schemes and returns the entire cache
    /** @return all registered schemes; for trusted code, after the modules of all schemes in @ref SchemeMap have
        been loaded

        Each pending scheme is initialized as by a lookup with getScheme(): its initialization, which only trusted code
        registers, runs as the deferred initialization of trusted code, or detached from a trusted (governed) sandbox,
        so that the scheme is registered for every caller also when a sandboxed caller makes the call; it runs without
        the lock of the registry, and the scheme stays pending while it runs.  The initializations run one after the
        other: when one raises an exception, the others still run, and then the first exception is raised again; one
        that fails or returns without registering its scheme for trusted code is not kept, one that does so for a
        sandboxed caller stays pending for the next caller, unless the scheme was changed while it ran, and leaves the
        revision of the registry (getRegistryRevision()) as it was.

        @note For code that a sandbox governs, the modules of @ref SchemeMap are not loaded (qore#9062), and the
        schemes registered in the process are returned; the next call of trusted code loads them.  The pending
        initializations still run, and may load the modules that trusted code wrote into them, as far as the policies
        of the sandbox allow; the lookups made in them load no module.  The host loads the modules of the schemes that
        its sandboxes use;
        @ref listAllSchemeNames() returns the names of all known schemes without loading any module
    */
    static hash<string, hash<ConnectionSchemeInfo>> getLoadAll() {
        # sandboxed code loads no module of SchemeMap (qore#9062): the pass over SchemeMap is skipped, and the cache is
        # not certified as fully loaded for later callers
        bool sandboxed = SandboxManager::isSandboxed();
        # each pending scheme is initialized once per call, also the ones that initializations and module loads add,
        # without the lock of the registry (see initPending()); a pending registration resets load_all, and the cache
        # is certified only when nothing is pending
        hash<string, bool> tried = {};
        bool checked_known_schemes = False;
        while (True) {
            list<string> schemes = ();
            {
                bool needs_lock = !lck.lockOwner();
                *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
                if (load_all) {
                    return cache;
                }
                foreach string scheme in (keys initmap) {
                    if (!tried{scheme}) {
                        schemes += scheme;
                        tried{scheme} = True;
                    }
                }
                if (!schemes && (checked_known_schemes || sandboxed)) {
                    # an initialization that another thread runs keeps its scheme pending
                    if (!sandboxed && !initmap) {
                        load_all = True;
                    }
                    return cache;
                }
            }

            if (schemes) {
                # each runs on its own, so that a failed one does not drop the others (qore#9062): after a failure,
                # the others run, and the first exception is raised again
                for (int n = 0; n < schemes.size(); ++n) {
                    try {
                        ConnectionSchemeCache::initPendingScheme(schemes[n]);
                    } catch (hash<ExceptionInfo> ex) {
                        for (int j = n + 1; j < schemes.size(); ++j) {
                            try {
                                ConnectionSchemeCache::initPendingScheme(schemes[j]);
                            } catch (hash<ExceptionInfo> ex1) {
                                # only the first exception is raised
                            }
                        }
                        rethrow;
                    }
                }
            } else {
                # Check the immutable built-in scheme map once. Module initialization can add pending callbacks, so
                # loop once more before marking the registry fully loaded.
                map ConnectionSchemeCache::getSchemeImpl($1, False), keys SchemeMap;
                checked_known_schemes = True;
            }
        }
    }

    #! Runs the initialization of a pending scheme (see initPending()), taking the lock of the registry if needed
    private:internal static initPendingScheme(string scheme) {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        ConnectionSchemeCache::initPending(scheme, needs_lock);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the entire cache
    static hash<string, hash<ConnectionSchemeInfo>> get() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        return cache;
    }

    #! Returns the number of types in the cache
    static int size() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        return cache.size();
    }

    #! Returns True if the cache is empty, False if not
    static bool empty() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        return cache.empty();
    }

    #! Returns a list of all cached schemes
    /**
    */
    static *list<string> listSchemes() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        return keys cache;
    }

    #! Returns all known scheme names without forcing deferred providers to load
    /** @return a sorted list of all known scheme names, including registered, cached, and deferred schemes
    */
    static list<string> listAllSchemeNames() {
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;

        hash<auto> schemes = (map {$1: True}, keys SchemeMap);
        schemes += (map {$1: True}, keys cache);
        schemes += (map {$1: True}, keys initmap);
        return sort(keys schemes);
    }

    # process-wide registry getter (qore#8245)
    #! Returns info for the given connection scheme or @ref nothing if not present
    /** @param scheme the scheme for the connection

        @return info for the given connection scheme; @ref NOTHING is returned if the scheme is not
        registered

        @note For code that a sandbox governs, no module of a scheme is loaded (qore#9062): a scheme whose module is
        not loaded is not resolved, and @ref NOTHING is returned; the initialization of a pending scheme that trusted
        code registered still runs (see getSchemeImpl())
    */
    static *hash<ConnectionSchemeInfo> getScheme(string scheme) {
        return getSchemeImpl(scheme, False);
    }

    # process-wide registry getter (qore#8245)
    #! Returns info for the given connection scheme or throws an exception if not present
    /** @param scheme the scheme for the connection provider

        @return info for the given connection scheme; an exception is thrown if the scheme is unknown

        @throw SCHEME-ERROR the scheme is unknown, or the caller is governed by a sandbox and the module of the
        scheme in @ref SchemeMap is not loaded: sandboxed code loads no connection scheme module on demand
        (qore#9062)
    */
    static hash<ConnectionSchemeInfo> getSchemeEx(string scheme) {
        return getSchemeImpl(scheme, True);
    }

    #! Returns info for the given connection scheme; either throws an exception if not present or returns @ref NOTHING
    /** @param scheme the scheme for the connection provider
        @param throw_exception if @ref True then an exception is thrown if the scheme cannot be resolved, otherwise
        @ref NOTHING is returned
        @param scheme_loader a closure taking a string scheme argument and returning
        <tt>*hash&lt;ConnectionSchemeInfo&gt;</tt>

        @return info for the given connection scheme or @ref NOTHING is returned if the scheme cannot be
        resolved and the \a throw_exception argument is @ref False

        @throw SCHEME-ERROR the scheme is unknown, or the caller is governed by a sandbox and the module of the
        scheme in @ref SchemeMap is not loaded; only thrown if the \a throw_exception argument is @ref True

        @note code that a sandbox governs loads no module of a scheme (qore#9062): neither the module of the scheme in
        @ref SchemeMap nor the modules that the data provider index names for it are loaded, so only schemes that are
        registered (or pending) in the process are resolved, apart from what \a scheme_loader returns; the
        initialization of a pending scheme, which only trusted code registers, runs as for any caller (see
        initPending()) and may load the modules that trusted code wrote into it, as far as the policies of the sandbox
        allow; one that fails or returns without registering the scheme for a sandboxed caller stays pending

        @note for code that is sandboxed or acts for sandboxed code, and for code restricted from process control (as
        with @ref Qore::PO_NO_PROCESS_CONTROL "PO_NO_PROCESS_CONTROL"), which cannot register schemes in the
        process-wide registry, and for a \a scheme_loader whose own code a restricting sandbox governs, also when
        trusted code gives it (qore#9320), \a scheme_loader is called without the lock of the registry held, so that
        it cannot block the other callers of the registry, and the scheme that it returns is not registered
    */
    static *hash<ConnectionSchemeInfo> getSchemeImpl(string scheme, bool throw_exception, *code scheme_loader) {
        # we have to grab the write lock if there is a scheme_loader
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;
        ConnectionSchemeCache::initPending(scheme, needs_lock);

        *hash<ConnectionSchemeInfo> rv = cache{scheme};
        if (rv) {
            return rv;
        }

        # Release the lock before calling load_module() to avoid an ABBA deadlock:
        #   Thread A: holds module_lock (loading a module whose init calls registerScheme())
        #             → waiting for lck (in registerScheme())
        #   Thread B: holds lck (here in getSchemeImpl())
        #             → waiting for module_lock (in checkSchemeModule()/tryLoadModule())
        # By releasing lck before calling load_module(), Thread B no longer holds lck
        # while waiting for the module lock, breaking the cycle.
        # SchemeMap is a const — safe to read without the lock.
        *string mod = SchemeMap{scheme};
        # code that a sandbox governs loads no module, neither the one of SchemeMap nor the ones that the index names
        # (qore#9062): the host loads the modules of the schemes that its sandboxes use
        bool sandboxed = SandboxManager::isSandboxed();
        bool loaded;
        if (!sandboxed) {
            # the lock is taken again on every path, also when the call raises an exception or the thread is cancelled
            # or its program interrupted while it runs: the caller releases it
            {
                if (needs_lock) {
                    lck.unlock();
                }
                on_exit if (needs_lock) {
                    defer_thread_cancel(sub () { lck.lock(); });
                }
                loaded = ProviderIndexUtil::checkSchemeModule(scheme);
            }
            if ((rv = cache{scheme})) {
                return rv;
            }
            if (mod) {
                if (needs_lock) {
                    lck.unlock();
                }
                on_exit if (needs_lock) {
                    defer_thread_cancel(sub () { lck.lock(); });
                }
                loaded = ConnectionSchemeCache::tryLoadModule(mod, throw_exception) || loaded;
            }
        }
        if (loaded) {
            # A module loaded above may register the scheme for *deferred* initialization (a pending
            # scheme) rather than registering it directly - for example TypeScriptActionInterface
            # registers each "tsrest-<app>" application connection scheme as pending when its module
            # is loaded. Run any pending init that appeared during the load so the scheme is
            # resolved within this same call instead of being reported as an unknown scheme.
            ConnectionSchemeCache::initPending(scheme, needs_lock);
            if (rv = cache{scheme}) {
                return rv;
            }
        }
        if (scheme_loader) {
            # the loader of a sandboxed caller gives the scheme to that caller only: the process-wide registry keeps
            # the schemes of trusted code (qore#6747); any manager: the loader builds the entry on the caller's thread
            # (qore#7838); the loader of a caller restricted from process control, which cannot register schemes,
            # and a loader whose own code is restricted run as a sandboxed caller's: without the lock of the registry,
            # and their schemes are not registered (qore#9320)
            if (ConnectionSchemeCache::trustedSchemeInit() || (DataProvider::mayRegisterShared()
                    && !ConnectionSchemeCache::runUnlocked(scheme_loader))) {
                if (rv = scheme_loader(scheme)) {
                    # an initialization of the scheme whose run a change of the scheme ended registers nothing for it
                    # (qore#9062)
                    if (ConnectionSchemeCache::endedRun(scheme)) {
                        return rv;
                    }
                    # do not cache a scheme entry carrying sandbox provenance or sandboxed-Program code (qore#6948)
                    # the entry of code that no deferred initialization runs is checked and marked: code that a
                    # sandbox governs that gets it from the cache cannot change it unchecked (qore#6948); the entry
                    # of a deferred initialization that trusted code registered is the module's own and is not
                    # marked, as in the data provider catalog, so a host must not lend it to tenant code (see
                    # DataProviderSandboxState::checkRegistrationOf() and "Process-Wide Registries" in the sandboxing
                    # documentation)
                    if (Priv::_trusted_scheme_init
                            || SandboxManager::markProcessWideRegistrationOf(sprintf("cache connection scheme %y in "
                                "the process-wide connection scheme cache", scheme), rv)) {
                        cache{scheme} = rv;
                        remove reg_serial{scheme};
                        remove initmap{scheme};
                        remove governed_init{scheme};
                        ConnectionSchemeCache::changeEndsRun(scheme);
                        ++registry_revision;
                    }
                    return rv;
                }
            } else if (needs_lock) {
                # the loader of a caller that cannot register schemes runs without the lock, so that it cannot block
                # the other callers of the registry (issue #7679); the registry is checked again afterwards, as it
                # can have changed while the loader ran
                {
                    lck.unlock();
                    # the lock is taken again on every path, also when the loader raises an exception or the thread
                    # is cancelled or its program interrupted while it runs: the caller releases it
                    on_exit defer_thread_cancel(sub () { lck.lock(); });
                    rv = scheme_loader(scheme);
                }
                if (*hash<ConnectionSchemeInfo> registered = cache{scheme}) {
                    return registered;
                }
                if (rv) {
                    return rv;
                }
            } else if (rv = scheme_loader(scheme)) {
                return rv;
            }
        }
        if (throw_exception) {
            if (sandboxed && mod && !get_module_hash().hasKey(mod)) {
                throw "SCHEME-ERROR", sprintf("module %y of connection provider scheme %y is not loaded and cannot be "
                    "loaded from a sandbox", mod, scheme);
            }
            throw "SCHEME-ERROR", sprintf("Connection provider scheme %y is not registered", scheme);
        }
    }

    #! Returns default option values for the given connection scheme
    /** @param scheme The connection scheme name

        @return A hash of default options

        @throw SCHEME-ERROR unknown / unsupported scheme

        @since ConnectionProvider 2.0
    */
    static *hash<auto> getDefaultOptionValues(string scheme) {
        return getDefaultOptionValues(ConnectionSchemeCache::getSchemeEx(scheme));
    }

    #! Returns the sensitive options, and the sensitive entries of options, in the option values of a connection
    /** For a caller that stores, logs or shows option values of a connection without the connection itself, such as a
        user interface with the values of a form.  The judgement is that of
        @ref DataProvider::SensitiveOptionEntries::get() "SensitiveOptionEntries::get()"; an option with the name
        \c headers or \c ping_headers of a scheme that does not declare its entries (see
        @ref dataprovider_sensitive_entries) is judged with the rule for HTTP headers.

        With \a for_display, \a url and the earlier values in \a other_values, every entry is named that the
        information of a connection with these options redacts as sensitive; a connection takes the names of headers
        that one option declares for all its header options, and so can redact more.  In an option without a rule for
        its entries, a connection masks the password of a URL and shows the rest, and it shows binary data and text that
        is not valid in its encoding if no credential is found in it; this method names such an option.

        It creates no connection and loads no module; it never returns a value or raises an exception with one.

        @param options the options of the connection scheme (\c options of @ref ConnectionSchemeInfo)
        @param values the values of the options
        @param for_display if @ref True, only the entries that the rules take for credentials are named, for a caller
        that shows the others; if not, every entry is named that is not known to be harmless
        @param url the parsed URL of the connection, if any (see @ref Qore::parse_url()): its user name and password
        are searched for in the entries like the values of the sensitive options
        @param other_values other hashes with values of the same options, if any, such as the ones that the options
        had before: those of the sensitive options are searched for in the entries too

        @return a hash with an entry for each option with a sensitive value; @ref nothing if there are none

        @par Example:
        @code{.py}
hash<ConnectionSchemeInfo> scheme = ConnectionSchemeCache::getSchemeEx("rest");
*hash<string, hash<SensitiveValueInfo>> found =
    ConnectionSchemeCache::getSensitiveEntries(scheme.options, values, True, parse_url(url));
map values{$1.key} = SensitiveOptionEntries::maskValue(values{$1.key}, $1.value), found.pairIterator();
        @endcode

        @since %ConnectionProvider 3.33
    */
    static *hash<string, hash<DataProvider::SensitiveValueInfo>> getSensitiveEntries(
            *hash<string, hash<ConnectionOptionInfo>> options, *hash<auto> values, *bool for_display,
            *hash<auto> url, *list<*hash<auto>> other_values) {
        foreach string name in (("headers", "ping_headers")) {
            if (options{name} && !options{name}.sensitive_entries) {
                options{name}.sensitive_entries = options.sensitive_headers
                    ? DataProvider::SensitiveOptionEntries::NamedHttpHeaderEntries
                    : DataProvider::SensitiveOptionEntries::HttpHeaderEntries;
            }
        }
        return DataProvider::SensitiveOptionEntries::get(options, values, for_display, url, other_values);
    }

    #! Returns default option values for the given connection scheme
    /** @param scheme_info The connection scheme

        @return A hash of default options

        @since ConnectionProvider 2.0
    */
    static *hash<auto> getDefaultOptionValues(hash<ConnectionSchemeInfo> scheme_info) {
        return map {$1.key: $1.value.default_value}, scheme_info.options.pairIterator(),
            exists $1.value.default_value;
    }

    #! The options that give a file location that is read when a client of the connection is created
    const FileLocationOptions = {
        "swagger": True,
        "openapi3": True,
        "asyncapi": True,
        "gcp_sa_json_path": True,
    };

    #! Checks the references to environment variables in a file location, without a static dependency on the module
    private static checkLocation(string location) {
        load_module("FileLocationHandler");
        object check = Class::forName("FileLocationHandler").getStaticMethod("checkEnvironmentReferences");
        check.call(location);
    }

    #! Refuses references to environment variables in the file locations for the code that gives them
    /** They are refused here, and not only when a client is created
    */
    private static checkLocations(hash<auto> options) {
        foreach auto location in (options{keys FileLocationOptions}.values()) {
            if (location.typeCode() == NT_STRING && location.find("$") >= 0 && !env_vars_allowed()) {
                ConnectionSchemeCache::checkLocation(location);
            }
        }
    }

    #! Refuses references to environment variables in an option that keeps them, for code that gets no variables
    /** The connection class replaces the references when it uses the option
    */
    private static checkKeptReferences(auto value) {
        if (value.typeCode() == NT_STRING && value.find("$") >= 0 && !env_vars_allowed()) {
            substitute_env_vars(value);
        }
    }

    #! Checks and returns options
    /** @param conn_name The connection name, for error reporting only
        @param scheme The connection scheme name
        @param options The options to validate
        @param check_required Check required options?

        @return Options after validation

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option

        @since ConnectionProvider 2.0
    */
    static hash<auto> validateConnectionOptions(string conn_name, string scheme, hash<auto> options,
            bool check_required = True) {
        return ConnectionSchemeCache::validateConnectionOptions(conn_name, ConnectionSchemeCache::getSchemeEx(scheme),
            options, check_required);
    }

    #! Checks and returns options
    /** @param conn_name The connection name, for error reporting only
        @param scheme_info The connection scheme
        @param options The options to validate
        @param check_required Check required options?

        @return Options after validation

        An option of type \c bool given as a string must be one of the spellings of a boolean value listed in
        @ref connectionprovider_bool_options; any other string, including an empty or whitespace-only string, raises
        \c CONNECTION-OPTION-ERROR

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option; the exception names the options but
        never contains their values, which can be credentials; the value of an option that is not marked
        \c sensitive is given only where it is needed to explain the error (a value that is not one of the
        option's allowed values)

        @since ConnectionProvider 2.0
    */
    static hash<auto> validateConnectionOptions(string conn_name, hash<ConnectionSchemeInfo> scheme_info,
            hash<auto> options, bool check_required = True) {
        hash<auto> orig_options = options;
        options = ConnectionSchemeCache::getDefaultOptionValues(scheme_info) + options;
        # the names in the errors are written with getErrorName(), which does not write a name that is not valid in its
        # encoding (qore#9006); the keys of the options provided in the errors of the required options are all known
        # options here, the unknown ones were refused first
        if (options) {
            # check for unknown options
            *hash<auto> unknown_opts = options - (keys scheme_info.options);
            if (unknown_opts) {
                # only the names of the options: their values can be credentials
                throw "CONNECTION-OPTION-ERROR", sprintf("Connection %s (type %y) has unknown option%s %s (known "
                    "options: %y)", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                    scheme_info.display_name, unknown_opts.size() == 1 ? "" : "s",
                    DataProvider::AbstractDataProvider::getErrorNames(keys unknown_opts),
                    keys scheme_info.options);
            }
            foreach hash<auto> i in (options.pairIterator()) {
                hash<ConnectionOptionInfo> info = scheme_info.options{i.key};
                if (!exists i.value) {
                    # if an option has no value, then we assume that it should be set to no value and delete it
                    # not including the option key will allow it to be set with the default value
                    delete options{i.key};
                    continue;
                }
                string type = info.type;
                if (*string nt = TypeMap{type}) {
                    type = nt;
                }
                string vtype = i.value.type();
                if (type != "any" && type != "auto" && vtype != type) {
                    if (type == Type::Int && i.value.intp()) {
                        if (info.type == "timeout") {
                            # the "timeout" type takes integers as milliseconds and converts
                            # relative date/time values to an integer number of milliseconds;
                            # the generic int conversion below would instead truncate a duration
                            # to whole seconds (1s -> 1, 1500ms -> 1)
                            timeout ms = i.value;
                            options{i.key} = ms;
                            continue;
                        }
                        options{i.key} = i.value.toInt();
                        continue;
                    }
                    if (type == "bool" && vtype == "string") {
                        # only the spellings of a boolean value are accepted (see connectionprovider_bool_options);
                        # any other string, including an empty one, raises an error: taking it as False would, for
                        # example, turn off the TLS verification of an ssl_verify_cert option (qore#8857)
                        *bool b = parse_boolean_strict(i.value);
                        if (!exists b) {
                            # the value of a sensitive option is never given, nor that of a string that is not valid
                            # in its encoding, which cannot be written as text (qore#8875)
                            throw "CONNECTION-OPTION-ERROR",
                                sprintf("Connection %s (type %y) option %y was passed with %s, which is not a "
                                    "boolean value; expecting for example \"true\", \"false\", \"yes\", \"no\", \"1\" "
                                    "or \"0\"", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                                    scheme_info.display_name, i.key,
                                    info.sensitive || !i.value.isEncodingValid()
                                        ? "a string"
                                        : sprintf("string %y", i.value));
                        }
                        options{i.key} = b;
                        continue;
                    }
                    if (type == "date" && vtype == "string") {
                        try {
                            options{i.key} = date(i.value);
                        } catch (hash<ExceptionInfo> ex) {
                            # the value of a sensitive option is never given, nor that of a string that is not valid
                            # in its encoding, which cannot be written as text (qore#9006)
                            throw "CONNECTION-OPTION-ERROR",
                                sprintf("Connection %s (type %y) option %y was passed with %s, which is not a date",
                                    DataProvider::AbstractDataProvider::getErrorName(conn_name),
                                    scheme_info.display_name, i.key,
                                    info.sensitive
                                        ? "a string"
                                        : DataProvider::AbstractDataProvider::getErrorValueDesc("string", i.value));
                        }
                        continue;
                    }
                    # A runtime type name does not describe assignability: closures and function references
                    # both satisfy code, and a typed collection reports only its container name.
                    try {
                        Reflection::Type target(DataProvider::OptimalQoreDataTypeMap{type} ?? type);
                        i.value = target.acceptsValue(i.value);
                        options{i.key} = i.value;
                    } catch (hash<ExceptionInfo> ex) {
                        if (ex.err != "UNKNOWN-TYPE" && ex.err != "RUNTIME-TYPE-ERROR") {
                            rethrow;
                        }
                        if (info.ignore_types{vtype}) {
                            delete options{i.key};
                            continue;
                        }
                        # The value and the underlying assignment diagnostic can contain credentials.
                        throw "CONNECTION-OPTION-ERROR",
                            sprintf("Connection %s (type %y) option %y was passed with type %s; expecting %y",
                                DataProvider::AbstractDataProvider::getErrorName(conn_name),
                                scheme_info.display_name, i.key, i.value.fullType(), type);
                    }
                }
                if (info.subst_env_vars) {
                    if (!info.keep_env_refs) {
                        options{i.key} = substitute_env_vars(i.value);
                    } else {
                        ConnectionSchemeCache::checkKeptReferences(i.value);
                    }
                }
                # verify against allowed values
                if (info.allowed_values && !info.allowed_values_creatable) {
                    bool ok;
                    # a value that cannot be compared with an allowed value is none of them (qore#9006), and the
                    # error describes it without its value, which can be a credential; AbstractDataProvider::
                    # checkOptions() compares and describes the same way with the same helpers
                    foreach hash<AllowedValueInfo> v in (info.allowed_values) {
                        if (DataProvider::AbstractDataProvider::isAllowedValue(i.value, v.value)) {
                            ok = True;
                            break;
                        }
                    }
                    if (!ok) {
                        # the value of a sensitive option is never given, nor a string that is not valid in its
                        # encoding (qore#9006)
                        throw "CONNECTION-OPTION-ERROR",
                            sprintf("Connection %s (type %y) option %y was passed with %s, but allowed values are: "
                                "%y", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                                scheme_info.display_name, i.key,
                                (info.sensitive || info.sensitive_entries)
                                    ? "a value that is not allowed"
                                    : DataProvider::AbstractDataProvider::getErrorValueDesc("value", i.value),
                                (map $1.value, info.allowed_values));
                    }
                }
                # verify against element allowed values
                if (info.element_allowed_values && !info.element_allowed_values_creatable) {
                    foreach auto val in (i.value) {
                        bool ok;
                        foreach hash<AllowedValueInfo> v in (info.element_allowed_values) {
                            if (DataProvider::AbstractDataProvider::isAllowedValue(val, v.value)) {
                                ok = True;
                                break;
                            }
                        }
                        if (!ok) {
                            # the value of a sensitive option is never given, nor a string that is not valid in its
                            # encoding (qore#9006)
                            throw "CONNECTION-OPTION-ERROR",
                                sprintf("Connection %s (type %y) option %y was passed with %s, but allowed element "
                                    "values are: %y", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                                    scheme_info.display_name, i.key,
                                    (info.sensitive || info.sensitive_entries)
                                        ? "an element value that is not allowed"
                                        : DataProvider::AbstractDataProvider::getErrorValueDesc("element value", val),
                                    (map $1.value, info.element_allowed_values));
                        }
                    }
                }
            }
            # the options of FileLocationOptions
            if (options.swagger || options.openapi3 || options.asyncapi || options.gcp_sa_json_path) {
                ConnectionSchemeCache::checkLocations(options);
            }
        }
        # check for required options
        if (check_required && scheme_info.required_options) {
            list<string> req_list = scheme_info.required_options.split("|");
            bool ok;
            list<string> missing;
            foreach string req in (req_list) {
                list<string> req_opt = req.split(",");
                # ignore "url" if present, as this is not an option
                if (req =~ /\burl\b/) {
                    req_opt = map $1, req_opt, $1 != "url";
                    if (!req_opt) {
                        continue;
                    }
                }
                # check which options are missing
                *hash<auto> have = options{req_opt};
                if (have.size() == req_opt.size()) {
                    ok = True;
                    break;
                }
                if (req_list.size() == 1) {
                    missing = keys ((map {$1: True}, req_opt) - keys have);
                }
            }
            if (!ok) {
                # only the names of the options provided: their values can be credentials
                if (missing) {
                    throw "CONNECTION-OPTION-ERROR", sprintf("connection %s (type %y) missing required options %y; "
                        "options provided: %y", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                        scheme_info.display_name, missing, keys orig_options);
                } else {
                    throw "CONNECTION-OPTION-ERROR", sprintf("connection %s (type %y) missing required options %s; "
                        "options provided: %y", DataProvider::AbstractDataProvider::getErrorName(conn_name),
                        scheme_info.display_name,
                        (foldl $1 + " OR " + $2, (map sprintf("%y", $1), req_list)), keys orig_options);
                }
            }
        }
        return options;
    }

    #! Try to load the given module
    private static bool tryLoadModule(string mod, bool throw_exception) {
        try {
            load_module(mod);
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (throw_exception) {
                rethrow;
            }
        }
        return False;
    }

    #! Deregisters a scheme in case module initialization fails for the module that registered it
    /** It removes the registration that the rollback was created for only: when the scheme was deregistered or
        registered again after that registration, by any thread and also after the initialization of a pending scheme
        whose run made the registration has ended, it removes nothing, and the later change stands (see
        @ref reg_serial; qore#9062)

        @param scheme the scheme for the connection provider
        @param serial the serial of the registration that the rollback removes
    */
    private:internal static deregisterSchemeIntern(string scheme, int serial) {
        # the rollback can run on a thread that holds the lock
        bool needs_lock = !lck.lockOwner();
        *AutoLock guard = needs_lock ? new AutoLock(lck) : NOTHING;

        if (reg_serial{scheme} === serial) {
            remove cache{scheme};
            remove reg_serial{scheme};
            ConnectionSchemeCache::changeEndsRun(scheme);
            # the cache is no longer certified as fully loaded (see getLoadAll())
            load_all = False;
            ++registry_revision;
        }
    }
}
}

namespace Priv {
#! True while the current thread runs the initialization of a pending scheme, which trusted code registered
thread_local *bool _trusted_scheme_init;

#! True while the current thread runs a registration of code that a trusted (governed) sandbox governs detached from
#! the sandbox (see ConnectionSchemeCache::runDetached())
thread_local *bool _detached_scheme_registration;

#! The runs of the initializations of pending schemes on the current thread: scheme -> token (see
#! ConnectionSchemeCache::endedRun())
thread_local *hash<string, int> _scheme_runs;

#! The schemes whose run on the current thread a new pending initialization that the thread registered replaced (see
#! ConnectionSchemeCache::initPending())
thread_local *hash<string, bool> _scheme_self_replaced;
}
