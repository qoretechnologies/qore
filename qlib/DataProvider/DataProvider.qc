# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DataProvider.qc module for data access and introspection

/* DataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Thread-local deferred publication batch collector used by DataProviderActionCatalog::resolveOutputTypes()
thread_local *list<hash<auto>> _dp_pub_batch;
thread_local *int _dp_pub_batch_id;
thread_local *int _dp_pub_batch_seq;
thread_local *list<code> _dp_pub_batch_cleanups;
#! Thread-local count of the schema locks that the thread holds; see PublishedSchemaObject::runWithSchemaLock()
thread_local *int _dp_schema_locks;
#! Thread-local registration scope; see DataProvider::runRegistrationScope()
thread_local *bool _dp_reg_scope;
#! Thread-local owners of the action definitions built in the registration scope: app -> action -> owner
thread_local *hash<string, hash<string, PublishedSchemaObject>> _dp_reg_owners;

#! set while the per-tenant type-cache host callback runs on this thread (qore#10127)
/** A type read that the callback itself makes (@ref DataProvider::DataProvider::getType() "getType()",
    @ref DataProvider::DataProvider::getTypeCache() "getTypeCache()") must not recurse back into the callback; while
    this is set, getCallerTypeView() reaches the process-wide cache for the callback's own reads so they are not
    recursed back into it.  The callback is host-owned, trusted code, so the process-wide cache is the right store for
    its reads.

    This holds only when the callback's own code is not in a module: getCallerTypeView() still asks
    SandboxManager::isCallingCodeSandboxed() while this is set, and that walks to the nearest frame that is not a
    module's.  A callback whose own code is in a module is therefore seen as the tenant-isolated caller below it and
    gets the built-in-only view, not the process-wide cache; such a host must take the cache with
    @ref DataProvider::DataProvider::getTypeCache() "getTypeCache()" beforehand (outside the callback, from
    non-sandboxed code) and build the tenant cache from it (qore#10127)
*/
thread_local *bool _dp_in_tenant_type_callback;

#! error codes that end the calling thread or its %Program and must never be swallowed (qore#10127)
/** A host type-cache callback that raises one of these is not an ordinary callback failure (which falls closed to the
    built-in types): the exception must propagate so the thread or %Program ends as asked
*/
const _dp_caller_end_errors = {
    "THREAD-CANCELLED": True,
    "PROGRAM-INTERRUPTED": True,
    "STACK-LIMIT-EXCEEDED": True,
    "SANDBOX-TIMEOUT": True,
    "SANDBOX-MEMORY-LIMIT": True,
};
/** @defgroup DataProviderGlobalOptions Data Provider Global Options
    These are constants for global data provider behavior

    @see
    - DataProvider::addOptions()
    - DataProvider::getOptions()
    - DataProvider::setOptions()
*/
#/@{
#! Enable servers
/** If this is set, then external server threads or programs may be started for data provider functionality; in this
    case the user must call @ref DataProvider::DataProvider::shutdown() "DataProvider::shutdown()" before exiting
*/
public const int DPO_EnableServers                  = (1 << 0);

#! Disable on-demand initialization
/** This option ensures that all eligible data providers are initialized immediately instead of when they are used;
    this can be useful for testing
*/
public const int DPO_DisableOnDemandInitialization  = (1 << 1);

#! Enable on-demand initialization of actions
/** This option ensures that data providers are initialized immediately but action initialization is deferred
*/
public const int DPO_EnableOnDemandActions          = (1 << 2);

#! Enable in-process servers
/** If this is set (and \c DPO_EnableServers is NOT set), then in-process JavaScript program pools will be used for
    data provider functionality instead of external server processes; this eliminates IPC overhead while supporting
    concurrent access through multiple in-process program instances
*/
public const int DPO_EnableInProcessServers         = (1 << 3);

#! The mask of all data provider options
public const DPO_AllOptions = (
    DPO_EnableServers
    | DPO_DisableOnDemandInitialization
    | DPO_EnableOnDemandActions
    | DPO_EnableInProcessServers
);
#/@}

#! One failure encountered while loading data provider modules declared by the environment
/** Returned by @ref DataProvider::loadProvidersFromEnvironmentWithReport().

    @since DataProvider 3.8
*/
public hashdecl DataProviderEnvironmentLoadFailureInfo {
    #! Qualification phase: registration-module, registration-map, or provider-module
    string phase;

    #! Exact module identity that failed
    string module;

    #! Original exception error code
    string error;

    #! Original exception description
    string description;

    #! Original exception argument
    auto argument;
}

#! One failure encountered while loading a built-in data provider factory module
/** Returned by @ref DataProvider::registerKnownFactoriesWithReport().

    @since DataProvider 3.8
*/
public hashdecl DataProviderFactoryModuleLoadFailureInfo {
    #! Exact factory module identity that failed
    string module;

    #! Original exception error code
    string error;

    #! Original exception description
    string description;

    #! Original exception argument
    auto argument;
}

# returns the offset of the "/" that ends the name of a data provider string, or -1 if there is none (qore#9695)
/* the name is the text before the first "/", or before the second one in an app action spec ("@app/action"), whose
   option string follows the action
*/
int sub dp_option_string_name_end(string spec) {
    int slash = spec.find("/");
    if (slash >= 0 && spec =~ /^@/) {
        slash = spec.find("/", slash + 1);
    }
    return slash;
}

# checks the curly brackets of a data provider string before its option string is taken out (qore#9695)
/* a string holds no option string, or one in balanced curly brackets that starts at the first "{", if it comes
   before the end of the name (the first "/", or the second one in an app action spec: "@app/action{...}"), and is
   followed by nothing or a "/" path; the only curly brackets of the path, with or without an option string, are
   those of path parameters such as "{id}" or "{name}.json": a name of letters, digits, "_", "." and "-" in brackets,
   which holds no option text, as an option value needs "="; any other bracket belongs to an option string that is
   not closed, that a "}" in a quoted value ends early, or to a second one, whose text the errors that give the name
   would show

   returns NOTHING if the string is valid, else the name that the error may give: the text before the first "{", or
   an empty string if a "}" comes before it, as the text before such a "}" can be the rest of options that were not
   opened
*/
*string sub dp_option_string_bracket_error(string spec) {
    int brace = spec.find("{");
    string prefix = brace < 0 ? spec : spec.substr(0, brace);
    if (prefix.find("}") >= 0) {
        return "";
    }
    if (brace < 0) {
        return;
    }
    string path;
    int slash = dp_option_string_name_end(spec);
    if (slash >= 0 && slash < brace) {
        # no option string: every bracket is in the path
        path = spec.substr(slash);
    } else {
        *list<auto> m = spec.substr(brace) =~ x/^({(?:(?>[^{}]*)|(?1))*})(.*)$/s;
        if (!m || (m[1].val() && m[1] !~ /^\//)) {
            return prefix;
        }
        path = m[1];
    }
    # the path parameters of the path are removed before it is checked for other brackets
    path =~ s/\{[A-Za-z0-9_.\-]+\}//g;
    if (path =~ /[{}]/) {
        return prefix;
    }
}

# splits a data provider string that dp_option_string_bracket_error() accepted (qore#9695)
/* returns "name": the string without its option string, and "opts": the option string with its brackets, if any;
   the option string starts at the first "{" only if it comes before the end of the name (see
   dp_option_string_name_end()): a "{" in the path starts a path parameter
*/
hash<auto> sub dp_split_option_string(string spec) {
    int brace = spec.find("{");
    int slash = dp_option_string_name_end(spec);
    if (brace < 0 || (slash >= 0 && slash < brace)) {
        return {"name": spec};
    }
    *list<auto> m = spec.substr(brace) =~ x/^({(?:(?>[^{}]*)|(?1))*})(.*)$/s;
    if (!m) {
        # not reached for a string that dp_option_string_bracket_error() accepted
        throw "PROVIDER-ERROR", "the option string of a data provider string cannot be parsed";
    }
    return {"name": spec.substr(0, brace) + m[1], "opts": m[0]};
}

#! Base class for schema objects that a process-wide data provider catalog may publish
/** REST schema modules use this base to identify the schema model to the DataProvider module. Publication examines
    native member storage, so this class requires no callbacks and DataProvider does not load a schema module.
    Private instances and per-Program caches are not published by construction.
*/
public class PublishedSchemaObject inherits Qore::Serializable {
    #! Runs a publication of values that reach this object with the writers of the object excluded
    /** The catalog publishes the values that a callback deferred with
        @ref DataProvider::deferPublishedObject() "DataProvider::deferPublishedObject()" for this object as their owner
        with this method: \a publish walks the values (which read the members of every object they reach with a lock
        that it does not wait for, and refuse with \c SANDBOX-REGISTRATION-BUSY if another thread changes them then),
        stores them and commits them.  A subclass whose members other threads change after the object was published
        (such as a REST schema, whose type builds write its caches) runs \a publish with the lock that those writers
        take held, so that they wait for the publication instead of failing it.  This class runs \a publish as it is.

        The lock is taken without the catalog lock held, and \a publish takes the catalog lock: a writer holding the
        lock may take the catalog lock, and code holding the catalog lock never takes the lock (see
        @ref dataprovider_deferred_output_type_publication).

        @param publish the publication to run; called with no arguments

        @return the value that \a publish returns

        @since DataProvider 3.31
    */
    auto runPublication(code publish) {
        return publish();
    }

    #! Runs code with the calling thread recorded as holding a lock that excludes the writers of a schema object
    /** A subclass calls it with such a lock held (such as the type build lock of a REST schema, see
        runPublication()), and runs in \a code what it does with the lock.  A catalog resolution of output types in
        a thread that holds such a lock does not collect a publication batch (see
        @ref DataProvider::deferPublishedObject() "DataProvider::deferPublishedObject()"): the batch would take the
        lock of another schema object with this one held, and two threads that take two such locks in opposite
        orders would wait for each other.  The record is the calling thread's own and ends when \a code returns or
        raises an exception, so no code can end a record that another call made (see
        @ref DataProvider::holdsSchemaLock() "DataProvider::holdsSchemaLock()").

        @param code the code to run; called with no arguments

        @return the value that \a code returns

        @since DataProvider 3.31
    */
    private static auto runWithSchemaLock(code code) {
        PublishedSchemaObject::enterSchemaLock();
        on_exit PublishedSchemaObject::leaveSchemaLock();
        return code();
    }

    #! Records that the calling thread holds a lock that excludes the writers of a schema object; see runWithSchemaLock()
    /** For a subclass whose code runs with the lock in its own frame: the calling frame ends the record with
        leaveSchemaLock() on every path out of it (\c on_exit).  A tenant's type build of a schema module runs so,
        as a frame of this module between the schema modules' frames would end the walk that classifies what the
        build creates for the tenant (see
        @ref DataProvider::AbstractDataProviderType::runTenantTypeBuild() "AbstractDataProviderType::runTenantTypeBuild()";
        qore#6947, qore#8966).  As for runWithSchemaLock(), code that a sandbox governs cannot call it

        @since DataProvider 3.31
    */
    private static enterSchemaLock() {
        # counted in a call of its own, which needs more of the stack than leaveSchemaLock(): the lock is never recorded
        # where the caller's stack is too short to end the record
        countSchemaLock();
    }

    #! Counts a lock that the calling thread holds; only for enterSchemaLock()
    private:internal static countSchemaLock() {
        _dp_schema_locks = (_dp_schema_locks ?? 0) + 1;
    }

    #! Ends a record of enterSchemaLock() of the calling thread
    /** @since DataProvider 3.31 */
    private static leaveSchemaLock() {
        if (_dp_schema_locks > 1) {
            --_dp_schema_locks;
        } else {
            remove _dp_schema_locks;
        }
    }
}

#! Data provider class
public class DataProvider {
    public {
        #! Base classes whose instances are shared when published in a process-wide data provider registry
        const list<string> PublishedObjectClasses = ("DataProvider::AbstractDataProviderType",
            "DataProvider::AbstractDataField", "DataProvider::PublishedSchemaObject");

        #! Map of known data provider factory names to modules
        const hash<string, string> FactoryMap = {
            # provided by the amqp module
            "amqp": "AmqpDataProvider",

            # provided by the jni module
            "accessread": "AccessDataProvider",

            "a2aclient": "A2aClientDataProvider",
            "aftership": "AftershipDataProvider",
            "anthropic": "AnthropicDataProvider",
            "assemblyai": "AssemblyAiDataProvider",
            "asyncapi": "AsyncApiDataProvider",
            "azure-openai": "AzureOpenAiDataProvider",
            "bedrock": "BedrockDataProvider",
            "connect": "ConnectDataProvider",
            "bfl": "BflDataProvider",

            "huggingface": "HuggingFaceDataProvider",
            "awsrestclient": "AwsRestClientDataProvider",
            "s3": "AwsS3DataProvider",
            "aws-textract": "AwsTextractDataProvider",
            "azure-documentintelligence": "AzureDocumentIntelligenceDataProvider",

            "baselinker": "BaseLinkerDataProvider",

            "bcrest": "CdsRestDataProvider",
            "bge-m3-fastapi": "BgeM3FastApiDataProvider",
            "bigcommerce": "BigCommerceDataProvider",
            "bitly": "BitlyDataProvider",
            "circle": "CircleDataProvider",

            # provided by the jni module
            "busylight": "BusyLightDataProvider",

            # provided by the cairo module
            "cairo": "CairoDataProvider",

            # provided by the jni module
            "camel": "CamelDataProvider",

            "cda": "CdaDataProvider",
            "cdsrest": "CdsRestDataProvider",
            "chargebee": "ChargebeeDataProvider",
            "cin7core": "Cin7CoreDataProvider",
            "clickfunnels": "ClickFunnelsDataProvider",
            "close": "CloseDataProvider",
            "csvread": "CsvUtil",
            "csvwrite": "CsvUtil",
            "dataframe": "DataProviderDataFrame",
            "db": "DbDataProvider",
            "deel": "DeelDataProvider",
            "deepgram": "DeepgramDataProvider",
            "deepseek": "DeepSeekDataProvider",
            "discord": "DiscordDataProvider",
            "discordws": "DiscordDataProvider",
            "dropbox": "DropboxDataProvider",
            "easypost": "EasyPostDataProvider",
            "elasticsearch": "ElasticSearchDataProvider",
            "elevenlabs": "ElevenLabsDataProvider",
            "opensearch": "OpenSearchDataProvider",
            "empathicbuilding": "EmpathicBuildingDataProvider",

            # provided by the jni module
            # provided by the jni module
            "emlread": "EmailDataProvider",

            "excelread": "ExcelDataProvider",
            "excelwrite": "ExcelDataProvider",

            "firecrawl": "FirecrawlDataProvider",
            "file": "FileDataProvider",
            "filepoller": "FilePoller",
            "fixedlengthread": "FixedLengthUtil",
            "fixedlengthwrite": "FixedLengthUtil",
            "hl7v2read": "Hl7v2Util",
            "hl7v2schema": "Hl7v2Util",
            "hl7v2write": "Hl7v2Util",
            # provided by the jni module
            "flyway": "FlywayDataProvider",

            "freshbooks": "FreshBooksDataProvider",
            "freshsales": "FreshsalesDataProvider",
            "ftpclient": "FtpClientDataProvider",
            "gemini": "GeminiDataProvider",
            "gorgias": "GorgiasDataProvider",
            "ftppoller": "FtpPoller",
            "gcal": "GoogleCalendarDataProvider",
            "gdrive": "GoogleDriveDataProvider",
            "gcs": "GoogleCloudStorageDataProvider",
            "google-documentai": "GoogleDocumentAiDataProvider",
            "gohighlevel": "GoHighLevelDataProvider",
            "generator": "GeneratorDataProvider",

            # provided by the geos module
            "geosgeojsonread": "GEOSDataProvider",
            "geosgeojsonwrite": "GEOSDataProvider",
            "geoswkbread": "GEOSDataProvider",
            "geoswkbwrite": "GEOSDataProvider",
            "geoswktread": "GEOSDataProvider",
            "geoswktwrite": "GEOSDataProvider",

            "gmail": "GmailDataProvider",

            # provided by the grpc module
            "grpc": "GrpcDataProvider",

            "httpclient": "HttpClientDataProvider",

            # provided by the imagemagick module
            "imagemagick": "ImageMagickDataProvider",

            # provided by the jni module
            "icsread": "IcsDataProvider",
            "icswrite": "IcsDataProvider",

            "insightly": "InsightlyDataProvider",

            "jotform": "JotformDataProvider",

            "fhirrest": "FhirRestDataProvider",
            "jsonread": "JsonFileDataProvider",
            "jsonwrite": "JsonFileDataProvider",

            # provided by the jni module
            "jasperreports": "JasperReportsDataProvider",

            # provided by the jni module
            "jdbc-dp": "JdbcDataProvider",

            # provided by the jni module
            "kafka": "KafkaDataProvider",

            "katana": "KatanaDataProvider",

            "linear": "LinearDataProvider",

            "linkedin": "LinkedInDataProvider",
            "linkedinorg": "LinkedInOrganizationsDataProvider",

            "mcpclient": "McpClientDataProvider",

            "ml": "DataProviderML",
            "model-registry": "QoreModelRegistry",

            "mailgun": "MailgunDataProvider",

            # provided by the jni module
            "mboxread": "EmailDataProvider",
            "msgread": "EmailDataProvider",

            "mewsrest": "MewsRestDataProvider",
            "memcached": "MemcachedDataProvider",
            "mongodb": "MongoDbDataProvider",

            # provided by the jni module
            "mqtt": "MqttDataProvider",

            "ndjson": "NdjsonDataProvider",

            # provided by the nats module
            "nats": "NatsDataProvider",
            "natsjetstream": "NatsJetStreamDataProvider",

            # provided by the jni module
            "odpread": "OdpDataProvider",
            "odpwrite": "OdpDataProvider",
            "odsread": "OdsDataProvider",
            "odswrite": "OdsDataProvider",
            "odtread": "OdtDataProvider",
            "odtwrite": "OdtDataProvider",
            "opcua": "OpcUaDataProvider",

            "grok": "GrokDataProvider",
            "groq": "GroqDataProvider",
            "together": "TogetherDataProvider",
            "fireworks": "FireworksDataProvider",
            "ollama": "OllamaDataProvider",
            "jina": "JinaDataProvider",
            "cohere": "CohereDataProvider",
            "mistral": "MistralDataProvider",
            "chroma": "ChromaDataProvider",
            "paddle": "PaddleDataProvider",

            "pinecone": "PineconeDataProvider",
            "pinecone-admin": "PineconeDataProvider",
            "weaviate": "WeaviateDataProvider",
            "milvus": "MilvusDataProvider",
            "tavily": "TavilyDataProvider",
            "exa": "ExaDataProvider",
            "llamaparse": "LlamaParseDataProvider",
            "unstructured": "UnstructuredDataProvider",
            "openai": "OpenAiDataProvider",
            "sglang": "SGLangDataProvider",
            "openapi3": "OpenApi3DataProvider",
            "perplexity": "PerplexityDataProvider",
            "pdf": "PdfDataProvider",
            "pdfco": "PdfCoDataProvider",
            "convertapi": "ConvertApiDataProvider",
            "segment": "SegmentDataProvider",
            "imap": "ImapClientDataProvider",
            "pop3": "Pop3ClientDataProvider",
            "stability-ai": "StabilityAiDataProvider",

            "stripe": "StripeDataProvider",

            # schema-driven applications generated by the RestSchemaActions module
            "bitbucket": "BitbucketDataProvider",
            "confluence": "ConfluenceDataProvider",
            "github": "GitHubDataProvider",
            "gitlab": "GitLabDataProvider",
            "intercom": "IntercomDataProvider",
            "klaviyo": "KlaviyoDataProvider",
            "xero": "XeroDataProvider",

            # provided by the jni module
            "powerpointread": "PowerPointDataProvider",
            "powerpointwrite": "PowerPointDataProvider",
            "qdrant": "QdrantDataProvider",
            "reddit": "RedditDataProvider",
            "redis": "RedisDataProvider",
            "restclient": "RestClientDataProvider",
            "restschema": "RestSchemaDataProvider",
            "salesforcerest": "SalesforceRestDataProvider",
            "sax": "SaxDataProvider",
            "servicenowrest": "ServiceNowRestDataProvider",
            "lemlist": "LemlistDataProvider",
            "sendcloud": "SendCloudDataProvider",
            "shippo": "ShippoDataProvider",
            "shipstation": "ShipStationDataProvider",
            "systemeio": "SystemeIoDataProvider",
            "customerio": "CustomerIoDataProvider",
            "instantly": "InstantlyDataProvider",
            "keap": "KeapDataProvider",
            "kit": "KitDataProvider",
            "apollo": "ApolloDataProvider",
            "constantcontact": "ConstantContactDataProvider",
            "smartsheet": "SmartSheetDataProvider",
            # provided by the jni module
            "spreadsheetread": "SpreadsheetDataProvider",
            "spreadsheetwrite": "SpreadsheetDataProvider",
            "square": "SquareDataProvider",
            "squarespace": "SquarespaceDataProvider",
            "tableau": "TableauDataProvider",
            "tally": "TallyDataProvider",

            "onedrive": "OneDriveDataProvider",
            "sharepoint": "SharePointDataProvider",

            # provided by the ssh2 module
            "sftpclient": "SftpClientDataProvider",
            "sftppoller": "SftpPoller",

            "smtpclient": "SmtpClient",

            # provided by the xml module
            "soap": "SoapDataProvider",

            "sseclient": "ServerSentEventClient",

            "swagger": "SwaggerDataProvider",

            # provided by the tar module
            "tar": "TarDataProvider",

            # provided by the jni module
            "tikaread": "TikaDataProvider",

            # provided by the xml module
            "webdavclient": "WebDavClientDataProvider",

            # provided by the ts-toolkit repo
            "ts-actions": "TypeScriptActionInterface",

            "wsclient": "WebSocketClient",

            # provided by the zip module
            "zip": "ZipDataProvider",

            "unbounce": "UnbounceDataProvider",

            "unleashed": "UnleashedDataProvider",

            # provided by the jni module
            "avroread": "AvroDataProvider",
            "avrowrite": "AvroDataProvider",
            "vcfread": "VcfDataProvider",
            "vcfwrite": "VcfDataProvider",

            "vertex-ai": "VertexAiDataProvider",

            # provided by the jni module
            "visioread": "VisioDataProvider",

            "wave": "WaveDataProvider",

            # provided by the jni module
            "wordread": "WordDataProvider",
            "wordwrite": "WordDataProvider",

            "woocommerce": "WooCommerceDataProvider",

            # provided by the yaml module
            "yamldoc": "YamlDocumentDataProvider",
            "yamlwrite": "YamlDocumentDataProvider",

            "zohobooks": "ZohoBooksDataProvider",
            "zohoinventory": "ZohoInventoryDataProvider",
            "zohoinvoice": "ZohoInvoiceDataProvider",
        };

        #! Map of known type path prefixes to modules
        const hash<string, string> TypeMap = {
            "qore/ftp": "FtpPollerUtil",
            "qore/sftp": "SftpPollerUtil",
            "qore/fsevents": "FsEventPollerUtil",
        };

        #! List of data provider factory modules
        const list<string> FactoryModuleList = keys (map {$1: True}, FactoryMap.iterator());
        # "map" is used above to ensure that the values only appear once in the final list

        #! An invalid app name
        const string NoApp = "$NO_APP";
    }

    private:internal {
        #! The modules of QORE_DATA_PROVIDERS in the environment that the module's Program got, read when the module
        #! is loaded: the code that calls the module may not read it (qore#9153)
        static *string env_data_providers = ENV.QORE_DATA_PROVIDERS;

        #! data provider factory cache
        static hash<string, AbstractDataProviderFactory> factory_cache = {};

        #! data provider factory module map
        static hash<string, string> factory_module_map = {};

        #! data provider factory cache lock
        static Gate factory_cache_lock();

        #! data provider data type cache
        static DataProviderTypeCache type_cache(True);

        #! the host callback that returns the per-tenant data provider type cache, if set (qore#10127)
        static *code<*DataProviderTypeCache()> tenant_type_cache_callback;

        #! guards the set-once check-and-set of tenant_type_cache_callback (qore#10127)
        static Mutex tenant_type_cache_lock();

        #! data provider type module map
        static hash<string, string> type_module_map = {};

        #! flag to allow automatic configuration from environment variables
        /** must be set before any requests for types or factories are made
        */
        static bool allow_env_config = False;

        #! flag that locks the \a allow_env_config var
        static bool env_config_locked = False;

        #! set of module already loaded
        static hash<string, bool> mod_map = {};

        #! Successfully completed environment registration maps
        /** Kept separate from provider-module loading so a module loaded for another purpose cannot cause its
            environment registration function to be skipped.
        */
        static hash<string, bool> env_registration_module_map = {};

        #! Leaf lock protecting environment-loader success caches
        /** The lock is held only while reading or updating the maps; module loads and registration callbacks always
            run outside it so nested provider initialization cannot deadlock.
        */
        static Mutex env_load_state_lock();

        #! Static initializer list
        /** Always changed with one operation: any thread can register an initializer while another one takes the list or
            puts initializers back.  It is never removed, only emptied, as the splice operator needs a list
        */
        static list<code> ilist = ();

        #! Deferred static initializers
        static list<*list<code>> ilist_save = ();

        #! Held by the thread that runs the static initializers, for the whole run
        /** Taken before the lock of the catalog (DataProviderActionCatalog), which the initializers need for what they
            register: a thread that holds the lock of the catalog only tries to take this one and never waits for it.
            No lock of the catalog's initialization state is held while a thread waits for this one.  Only
            checkStaticInitIntern() takes it
        */
        static Mutex static_init_lock();

        #! The process that @ref static_init_lock belongs to, as its fork generation (see Qore::get_fork_generation())
        /** See checkStaticInitFork()
        */
        static int static_init_fork_gen = get_fork_generation();

        #! Serializes checkStaticInitFork(); no other lock is taken and no code of others runs while it is held
        static Mutex static_init_fork_lock();

        #! Shutdown handlers; key -> handler
        static hash<string, code> smap = {};

        #! Global options
        static int options = 0;

        #! The hooks that the host gives modules, by module (setModuleHostHooks())
        static hash<string, hash<auto>> module_host_hooks;

        #! Serializes access to the module host hooks
        static Mutex module_host_hooks_lock();
    }

    #! Sets or clears the global logger
    /** @param logger the global data provider logger

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or the value records
        the provenance of a sandbox, runs the code of a sandboxed Program, or cannot be checked (qore#7745, qore#6948):
        it would change what the module does for other tenants and for trusted code
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information
        (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO"): the logger receives the messages that the module and
        the modules that log through it produce for every caller, which can name host information (ex: the modules of
        \c QORE_DATA_PROVIDERS, the paths of the data provider index; see @ref sandbox_ambient_host_data)

        @note the messages that the module produces for any caller, also for sandboxed code, go to this logger; the
        logger and its reachable parent loggers, appenders, layouts, filters, queues and thread pools (also behind one
        or more @ref Logger::LoggerWrapper "LoggerWrapper" instances) are shared via
        @ref Logger::LoggerWrapper::shareLoggerGraph() "LoggerWrapper::shareLoggerGraph()" so that restricted callers
        (including sandboxes with an isolation domain) can write log lines through it while remaining unable to change
        levels, appenders, layouts, filters, queues, thread pools or files.  An appender attached after
        setGlobalLogger() is not shared automatically; share it with @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()" or call setGlobalLogger() again.  An error raised by an appender itself (such
        as a write or disk-full error) propagates to the caller rather than being silently dropped.  A custom appender
        that keeps state in its own members changes that state only in an update scope of its own methods
        (@ref Qore::SandboxManager::updateSharedObject() "SandboxManager::updateSharedObject()"); see
        @ref logger_registered_appenders

        @since DataProvider 3.0
        @since DataProvider 3.12 code restricted from external information cannot set the logger
    */
    static setGlobalLogger(*LoggerInterface logger) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("set the global logger", NOTHING);
        # the logger receives the messages of every caller, which can name host information (qore#7597)
        if (!SandboxManager::callerMayReadExternalInfo()) {
            throw "INVALID-FUNCTION-ACCESS", "DataProvider::setGlobalLogger(): the logger receives the messages of "
                "every caller, which can name host information that the calling code may not read "
                "(PO_NO_EXTERNAL_INFO)";
        }
        DataProvider::checkNotRestricted("set the global logger", logger);
        if (logger) {
            LoggerWrapper::shareLoggerGraph(logger);
        }
        DataProviderGlobalLogger::logger = logger;
    }

    #! Sets the hooks that the host gives a module, before the module is loaded
    /** A module that runs code for sandboxed callers can need host code to do it: for example module-v8 runs a tenant's
        TypeScript actions with the tenant context, the token store and the egress meter that the host supplies
        (TypeScriptActionInterface::TenantActionRunner).  The host can load such a module lazily, in whichever thread
        first asks for one of its apps, schemes or factories, so it cannot always pass its hooks to the module itself
        after loading it; it sets them here, at startup, and the module reads them in its own initialization
        (getModuleHostHooks()).

        The hooks are set once per module: a second set raises an error, so code that runs later cannot replace them.
        Set them at startup before any user code is loaded, not only before the module: until they are set, any code
        that is neither sandboxed nor denied @ref Qore::PO_NO_PROCESS_CONTROL "process control" could take the module's
        slot first.  Give closures or call references, not objects: the registry keeps what it is given, and an object
        is shared by reference, so code holding it could change what the module calls.  The hooks are host code,
        created by the trusted code that sets them, and run as such.  Without hooks a module that needs them refuses
        the calls of sandboxed callers.

        @param module the name of the module the hooks are for
        @param hooks the hooks; the module documents their keys and signatures

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or the value records
        the provenance of a sandbox, runs the code of a sandboxed Program, or cannot be checked (qore#7745, qore#6948):
        it would change what the module does for other tenants and for trusted code
        @throw MODULE-HOST-HOOKS-ERROR hooks are set already for the module

        @par Example:
        @code{.py}
DataProvider::setModuleHostHooks("TypeScriptActionInterface", {
    "tenant_context_resolver": \Host::resolveTenantContext(),
});
        @endcode

        @since DataProvider 3.12
    */
    static setModuleHostHooks(string module, hash<auto> hooks) [dom=PROCESS_CONTROL] {
        # process-wide: the hooks decide what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("set a module's host hooks", hooks);
        AutoLock al(module_host_hooks_lock);
        if (exists module_host_hooks{module}) {
            throw "MODULE-HOST-HOOKS-ERROR", sprintf("the host hooks of module %y are set already", module);
        }
        module_host_hooks{module} = hooks;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the hooks that the host gives a module, if any (setModuleHostHooks())
    /** For a module's own trusted code, typically its initialization; code that a sandbox governs cannot read them.

        @param module the name of the module

        @return the hooks the host set for the module, or @ref nothing if it set none

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code (qore#7745)

        @since DataProvider 3.12
    */
    static *hash<auto> getModuleHostHooks(string module) [dom=PROCESS_CONTROL] {
        DataProvider::checkNotRestricted("read a module's host hooks", NOTHING);
        AutoLock al(module_host_hooks_lock);
        return module_host_hooks{module};
    }

    # process-wide registry getter (qore#8245)
    #! Returns the global data provider logger
    /** The logger is process-wide and set by trusted code: code that is sandboxed or acts for sandboxed code does not
        get the logger object, as if no logger were set, so that it cannot change the host's logger or use it
        directly (see @ref sandbox_process_wide_registries); the messages that the module produces while it serves
        such code still go to the logger.  Code restricted from external information
        (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO") does not get it either, as it receives the messages of
        every caller, which can name host information (an appender that such code added to it would get them; see
        @ref sandbox_ambient_host_data)

        @return the global data provider logger, or @ref nothing "NOTHING" if none is set or if the caller is code that
        is sandboxed or acts for sandboxed code, or that may not read external information

        @since DataProvider 3.0
        @since DataProvider 3.12 sandboxed code and code restricted from external information do not get the logger
    */
    static *LoggerInterface getGlobalLogger() {
        # the logger is process-wide and configured by the host: not handed to sandboxed code (qore#6746), nor to
        # code that may not read the host information that the messages of other callers name (qore#7597)
        if (!SandboxManager::isProcessWideRegistrationAllowed() || !SandboxManager::callerMayReadExternalInfo()) {
            return;
        }
        return DataProviderGlobalLogger::logger;
    }

    #! Adds the given global data provider options
    /** @param options a bitfield of global data provider options (DPO_*)

        @throw INVALID-OPTIONS Invalid options provided

        @since DataProvider 3.0
    */
    static addOptions(int options) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("change the global options", NOTHING);
        DataProvider::checkOptions(options);
        DataProvider::options |= options;
    }

    #! Removes the given global data provider options
    /** @param options a bitfield of global data provider options (DPO_*)

        @throw INVALID-OPTIONS Invalid options provided

        @since DataProvider 3.0
    */
    static removeOptions(int options) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("change the global options", NOTHING);
        DataProvider::checkOptions(options);
        DataProvider::options &= ~options;
    }

    #! Returns global data provider options
    /** @return global data provider options

        @since DataProvider 3.0
    */
    static int getOptions() {
        return options;
    }

    #! Replaces data provider global options with the value provided
    /** @param options a bitfield of global data provider options (DPO_*)

        @throw INVALID-OPTIONS Invalid options provided

        @since DataProvider 3.0
    */
    static setOptions(int options) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("change the global options", NOTHING);
        DataProvider::checkOptions(options);
        DataProvider::options = options;
    }

    #! Checks for valid global data provider options
    /** @param options a bitfield of global data provider options (DPO_*)

        @since DataProvider 3.0
    */
    static checkOptions(int options) {
        if (!(options & ~DPO_AllOptions)) {
            return;
        }
        throw "INVALID-OPTIONS", sprintf("Data provider option value %s has invalid bits set (mask: %s)",
            get_bit_string(options), get_bit_string(DPO_AllOptions));
    }

    #! Register a new data provider factory
    /** Restricted code registers no factory: a factory name that it took would be denied to the module that owns it;
        code that a sandbox governs registers only a factory that records no sandbox (qore#7745).

        Every caller of getFactory() gets the factory itself, so it is published before it is stored
        (see @ref sandbox_published_objects): it is registered process-wide, and it and the data provider types and
        fields that it holds get the shared mark, so that restricted code cannot change, delete, copy or serialize them
        (qore#8245); code that a sandbox governs freezes only what it created in Qore::SandboxManager::callDetached().

        @param factory the new data provider factory

        @throw PROVIDER-ERROR the given provider has already been registered
        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, also
        through a policy barrier or a system-policy capability, or a sandbox governs it and the registered value records
        the provenance of a sandbox or runs the code of a sandboxed Program (create it in
        Qore::SandboxManager::callDetached(); since %DataProvider 3.12); or the publication of the factory was
        refused, also because another thread holds a lock of an object that it reaches, or because the factory's
        class is declared by a module that is not library code and that restricted code loaded first, which the message
        names with the remedy (see @ref sandbox_published_objects; since %DataProvider 3.14)
    */
    static registerFactory(AbstractDataProviderFactory factory) [dom=PROCESS_CONTROL] {
        # a factory name taken by restricted code would be denied to the module that owns it
        try {
            DataProviderSandboxState::checkPublicationOf("data provider factory", factory.getName(), factory);
        } catch (hash<ExceptionInfo> ex) {
            SandboxPublication::explainRefusal(factory, "factory", ex);
            rethrow;
        }
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () { DataProvider::registerFactory(factory); });
            return;
        }
        # a name that is taken (and not by the same class of the same module, injected again) is refused before the
        # factory is published, so that a refused registration does not leave the caller's factory frozen; the store
        # below checks again under the lock
        {
            # the factory's metadata is read before the Gate is taken (see the store below)
            string fname = factory.getName();
            string fclass = factory.className();
            *string mod_name = Class::getClass(factory).getModuleName();
            factory_cache_lock.enter();
            on_exit factory_cache_lock.exit();
            if (factory_cache{fname} && !(mod_name && factory_module_map{fclass} == mod_name)) {
                throw "PROVIDER-ERROR", sprintf("provider %y has already been registered", fname);
            }
        }
        # every caller gets the factory: it is published (registered, and frozen with the types and fields that it
        # holds) before it is stored, so that restricted code cannot change, delete, copy or serialize it (qore#8245)
        try {
            DataProviderSandboxState::publish("data provider factory", factory.getName(), factory,
                DataProviderSandboxState::FactoryClasses);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DATA-PROVIDER-REGISTRATION-DENIED") {
                SandboxPublication::explainRefusal(factory, "factory", ex);
            }
            rethrow;
        }
        # Resolve object-backed metadata before taking the shared registry Gate. AOT module
        # initialization can register factories concurrently in separate Programs, and these
        # calls can acquire the factory class's Program parse lock. Holding the Gate while
        # acquiring that lock inverts the order used by another module initializer that owns
        # the parse lock and is waiting for the Gate.
        string name = factory.getName();
        string new_class_name = factory.className();
        *string new_module_name = Class::getClass(factory).getModuleName();

        *AbstractDataProviderFactory previous_factory;
        *string previous_class_name;
        *string previous_module_name;
        DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
            factory_cache_lock.enter();
            on_exit factory_cache_lock.exit();

            previous_factory = factory_cache{name};
            if (previous_factory) {
                # check if factory is being re-registered after module injection
                if (!(new_module_name && factory_module_map{new_class_name} == new_module_name)) {
                    throw "PROVIDER-ERROR", sprintf("provider %y has already been registered", name);
                }
                previous_class_name = previous_factory.className();
                previous_module_name = factory_module_map{previous_class_name};
            }
            if (exists new_module_name) {
                factory_module_map{new_class_name} = new_module_name;
            }
            factory_cache{name} = factory;
            return True;
        });

        # Roll back exactly this registration if module initialization fails.
        # Re-registration during module injection must restore the previous factory
        # rather than deregistering a factory that was already valid before the load.
        ImplicitModuleTransaction::add(sub () {
            DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
                factory_cache_lock.enter();
                on_exit factory_cache_lock.exit();

                remove factory_module_map{new_class_name};
                if (previous_factory) {
                    factory_cache{name} = previous_factory;
                    if (exists previous_module_name) {
                        factory_module_map{previous_class_name} = previous_module_name;
                    }
                } else {
                    remove factory_cache{name};
                }
                return True;
            });
        });
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider factory or @ref nothing if not present
    /** @param name the name of the data provider factory to retrieve

        @return the given data provider factory, or @ref nothing if the factory is unknown

        @throw PROVIDER-ERROR the caller is governed by a sandbox and the factory is known (in @ref FactoryMap or the
        data provider index) but its module is not loaded in the current process

        @note A sandboxed caller can retrieve factories that are already registered in the process, but cannot load
        factory modules on demand; for factory metadata without loading modules, use
        @ref tryGetFactoryInfoAsData() or
        @ref ProviderIndexUtil::ProviderIndexUtil::tryGetIndexedFactoryInfo() "ProviderIndexUtil::tryGetIndexedFactoryInfo()"
    */
    static *AbstractDataProviderFactory getFactory(string name) {
        DataProvider::checkRequest();
        *AbstractDataProviderFactory factory;
        {
            factory_cache_lock.enter();
            on_exit factory_cache_lock.exit();
            factory = factory_cache{name};
        }
        if (factory) {
            return factory;
        }
        if (SandboxManager::isSandboxed()) {
            if (FactoryMap.hasKey(name) || inlist(name, ProviderIndexUtil::getIndexedFactories() ?? ())) {
                throw "PROVIDER-ERROR", sprintf("data provider factory %y is not loaded and cannot be loaded from "
                    "a sandbox", name);
            }
            return;
        }
        if (!ProviderIndexUtil::checkFactoryModule(name)) {
            *string module_name = FactoryMap{name} ?? DataProvider::tryGetFactoryModuleName(name);
            if (!module_name) {
                return;
            }
            if (!DataProvider::tryLoad(module_name)) {
                return;
            }
        }
        factory_cache_lock.enter();
        on_exit factory_cache_lock.exit();
        return factory_cache{name};
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider factory or throws an exception if not present
    /** @param name the name of the data provider to retrieve

        @return the given data provider; an exception is thrown if the data provide is unknown

        @throw PROVIDER-ERROR the given provider is unknown
    */
    static AbstractDataProviderFactory getFactoryEx(string name) {
        *AbstractDataProviderFactory factory = DataProvider::getFactory(name);
        if (!factory) {
            throw "PROVIDER-ERROR", sprintf("data provider factory %y is unknown; known data provider factories: %y",
                name, DataProvider::listFactories());
        }
        return factory;
    }

    #! Returns a data provider object from the given factory, created with the given constructor options
    /** @param path the \c "/"-separated path to the target data provider; the first element is the factory name
        @param template_options options with templated values; only the keys in this hash are relevant, as they
        indicate options that will be present at a later time when their values can be derived; the values provided in
        this call are assumed to be in an implementation-dependent templated format and should be ignored
        @param options factory creation options

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown

        @since DataProvider 2.7.1
    */
    static AbstractDataProvider getFactoryObjectWithTemplate(string path, *hash<auto> template_options,
            *hash<auto> options) {
        AbstractDataProvider provider;
        {
            list<string> path_list = path.split("/");
            provider = DataProvider::getFactoryEx(shift path_list).createWithTemplate(template_options,
                options);
            map provider = provider.getChildProviderEx($1), path_list;
        }
        return provider;
    }

    #! Returns a data provider object from the given factory, created with the given options and example data
    /** @param path the \c "/"-separated path to the target data provider; the first element is the factory name
        @param example example data to process
        @param options factory creation options

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown

        @since DataProvider 2.7.1
    */
    static AbstractDataProvider getFactoryObjectFromExample(string path, data example, *hash<auto> options) {
        AbstractDataProvider provider;
        {
            list<string> path_list = path.split("/");
            provider = DataProvider::getFactoryEx(shift path_list).getProviderFromExample(example, options);
            map provider = provider.getChildProviderEx($1), path_list;
        }
        return provider;
    }

    #! Returns a data provider object from the given factory, created with the given options and example data
    /** @param path the \c "/"-separated path to the target data provider; the first element is the factory name
        @param example example data to process
        @param options factory creation options

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown

        @since DataProvider 2.7.1
    */
    static AbstractDataProvider getFactoryObjectFromExample(string path, InputStream example, *hash<auto> options) {
        AbstractDataProvider provider;
        {
            list<string> path_list = path.split("/");
            provider = DataProvider::getFactoryEx(shift path_list).getProviderFromExample(example, options);
            map provider = provider.getChildProviderEx($1), path_list;
        }
        return provider;
    }

    #! Returns a data provider object from the given factory, created with the given constructor options
    /** @param path the \c "/"-separated path to the target data provider; the first element is the factory name
        @param options factory creation options

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown
    */
    static AbstractDataProvider getFactoryObject(string path, *hash<auto> options) {
        AbstractDataProvider provider;
        {
            list<string> path_list = path.split("/");
            provider = DataProvider::getFactoryEx(shift path_list).create(options);
            map provider = provider.getChildProviderEx($1), path_list;
        }
        return provider;
    }

    #! Returns a data provider object from the given factory string
    /** Factory options are given as string-formatted hash in curly brackets and child data providers are separated by
        forward slashes; the options are read with
        @ref Util::parse_to_qore_literal_value() "parse_to_qore_literal_value()": they hold literal values and inline
        data only, and an expression (\c %EVAL=) or a placeholder that reads a file or a URL raises
        \c PROVIDER-ERROR (pass the options of a factory as a hash from code to give it a value read from elsewhere);
        the string holds one option string at most, which starts at the first \c "{" if it comes before the first
        \c "/", and is followed by nothing or a \c "/" path; with or without an option string, a child name in the
        path may hold path parameters such as \c "{id}" or \c "{name}.json" (a name of letters, digits, \c "_",
        \c "." and \c "-" in curly brackets, as in \c "swagger{schema=pets.json}/pets/{id}/get" or
        \c "factory/pets/{id}"): any other curly bracket (of an option string
        that is not closed, or of a second one; also in the name of the factory or of a child data provider) raises
        \c PROVIDER-ERROR, which names only the text before the first \c "{"

        @par Example:
        @code{.py}
AbstractDataProvider db = DataProvider::getFactoryObjectFromString("db{datasource=oracle:user/password@db}/my_table");
        @endcode

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown; the option string cannot be
        parsed, has a form that is not a literal value or is not one string in balanced curly brackets (the error
        never gives the option string)

        @since %DataProvider 3.33 the options are read as literal values only (issue 9695)
    */
    static AbstractDataProvider getFactoryObjectFromString(string name) {
        hash<FactoryInfo> info = DataProvider::getFactoryInfoFromString(name);
        AbstractDataProvider provider = DataProvider::getFactoryEx(info.name).create(info.options);
        map provider = provider.getChildProviderEx($1), info.path_list;
        return provider;
    }

    #! Returns a data provider object from the given factory string using environment variables to find the factory
    /** Factory options are given as string-formatted hash in curly brackets and child data providers are separated by
        forward slashes; the options are read with
        @ref Util::parse_to_qore_literal_value() "parse_to_qore_literal_value()": they hold literal values and inline
        data only, and an expression (\c %EVAL=) or a placeholder that reads a file or a URL raises
        \c PROVIDER-ERROR (pass the options of a factory as a hash from code to give it a value read from elsewhere);
        the string holds one option string at most, which starts at the first \c "{" if it comes before the first
        \c "/", and is followed by nothing or a \c "/" path; with or without an option string, a child name in the
        path may hold path parameters such as \c "{id}" or \c "{name}.json" (a name of letters, digits, \c "_",
        \c "." and \c "-" in curly brackets, as in \c "swagger{schema=pets.json}/pets/{id}/get" or
        \c "factory/pets/{id}"): any other curly bracket (of an option string
        that is not closed, or of a second one; also in the name of the factory or of a child data provider) raises
        \c PROVIDER-ERROR, which names only the text before the first \c "{"

        @par Example:
        @code{.py}
AbstractDataProvider db = DataProvider::getFactoryObjectFromStringUseEnv("db{datasource=oracle:user/password@db}/my_table");
        @endcode

        @throw PROVIDER-ERROR the given provider factory or child provider is unknown; the option string cannot be
        parsed, has a form that is not a literal value or is not one string in balanced curly brackets (the error
        never gives the option string)

        @since %DataProvider 3.33 the options are read as literal values only (issue 9695)
    */


    static AbstractDataProvider getFactoryObjectFromStringUseEnv(string name) {
        hash<FactoryInfo> info = DataProvider::getFactoryInfoFromString(name);

        AbstractDataProviderFactory factory;
        if (*AbstractDataProviderFactory cached = DataProvider::getFactory(info.name)) {
            factory = cached;
        } else if (!SandboxManager::isSandboxed()) {
            if ((*string factory_name = FactoryMap{info.name}) && DataProvider::tryLoad(factory_name)) {
                factory = DataProvider::getFactoryEx(info.name);
            } else {
                *object v = DataProvider::loadFromEnvironment("get_data_provider_map", "data provider", <SymbolInfo>{
                    "type": "factory",
                    "name": info.name,
                });
                if (v) {
                    factory = cast<AbstractDataProviderFactory>(v);
                }
            }
        }
        if (factory) {
            AbstractDataProvider provider = factory.create(info.options);
            map provider = provider.getChildProvider($1), info.path_list;
            return provider;
        }

        # the name of the factory only: the string can hold an option string with credentials (qore#9695)
        throw "FACTORY-ERROR", sprintf("data provider factory %y is unknown", info.name);
    }

    #! Returns a hash of factory information from a string
    private static hash<FactoryInfo> getFactoryInfoFromString(string name) {
        # the errors of the options name only the text before the first "{": the option pattern can end inside a
        # quoted option value, which is then part of the rest of the string; if a "}" comes first, the text before it
        # can be the rest of options that were not opened, and they name nothing (qore#9695)
        string shown_name;
        {
            int brace = name.find("{");
            *string before = brace >= 0 && name.substr(0, brace).find("}") < 0 ? name.substr(0, brace) : NOTHING;
            shown_name = exists before
                ? sprintf("data provider factory string %y", before)
                : "a data provider factory string";
        }
        # the brackets are checked before anything is taken out of the string: the errors of the callers give the
        # name, which must hold no text of the options (qore#9695)
        if (exists (*string bad = dp_option_string_bracket_error(name))) {
            throw "PROVIDER-ERROR", sprintf("the option string of %s cannot be parsed: it must be one option string "
                "in balanced curly brackets after the name, followed by nothing or a \"/\" path whose only curly "
                "brackets are path parameters such as \"{id}\" (ex: \"swagger{schema=pets.json}/pets/{id}/get\")",
                bad.val() ? sprintf("data provider factory string %y", bad) : "a data provider factory string");
        }
        # the option string, if any, without its brackets; a "{" after the first "/" starts a path parameter
        hash<auto> split = dp_split_option_string(name);
        name = split.name;
        *string opts = split.opts ? split.opts.substr(1, -1) : NOTHING;
        auto options;
        if (opts) {
            # literal values and inline data only: a factory string runs no %EVAL= and reads no file or URL of a
            # placeholder; the error never gives the option string, which can hold credentials (qore#9695)
            try {
                options = parse_to_qore_literal_value(opts);
            } catch (hash<ExceptionInfo> ex) {
                # the description of a LITERAL-VALUE-ERROR holds only fixed text; any other error of the parser can
                # quote the option string, so it is not shown
                throw dp_is_ended_error(ex.err) ? ex.err : "PROVIDER-ERROR", sprintf(
                    "the option string of %s cannot be parsed%s", shown_name,
                    ex.err == "LITERAL-VALUE-ERROR" ? ": " + ex.desc : "");
            }
            if (exists options && options.typeCode() != NT_HASH) {
                throw "PROVIDER-ERROR", sprintf("the option string of %s does not parse to type \"hash\"; got "
                    "type %y instead", shown_name, options.type());
            }
        }
        list<string> path_list = name.split("/");
        return <FactoryInfo>{
            "name": shift path_list,
            "path_list": path_list,
            "options": options,
        };
    }

    #! Returns a list of registered data provider factories
    /** @return the names of the factories registered in the current process, in no particular order

        @note A factory whose module has not been loaded is not registered; with a data provider index, factory
        modules are loaded on demand, so this list is not the list of the factories available;
        @ref listKnownFactories() returns that list without loading any module

        @see listKnownFactories()
    */
    static *list<string> listFactories() {
        factory_cache_lock.enter();
        on_exit factory_cache_lock.exit();
        return keys factory_cache;
    }

    #! Returns the names of all data provider factories known in the current process, without loading any module
    /** Data provider factory modules are loaded on demand, so the factories registered in the process
        (@ref listFactories()) are generally only some of the factories available; this returns the factories that
        are registered, in the data provider index, or in @ref FactoryMap, the built-in map of known factories.

        If the index records the info of its factories (see
        @ref ProviderIndexUtil::ProviderIndexUtil::hasIndexedFactoryInfo() "ProviderIndexUtil::hasIndexedFactoryInfo()"),
        an indexed factory is only returned if it has info in the index, since every factory registered when the
        index was built has info in it: a factory that the index maps to a module without info, as with a known
        factory whose module registered none, is not available.  A known factory that is not in the index at all is
        returned in any case, since its module may have been installed after the index was built.

        @return the sorted names of the known data provider factories; the info of each can be retrieved without
        loading its module when the index records it with @ref tryGetFactoryInfoAsData()

        @par Example:
        @code{.py}
# the info of every available factory
list<hash<auto>> factories = map $1, (map DataProvider::tryGetFactoryInfoAsData($1),
    DataProvider::listKnownFactories()), exists $1;
        @endcode

        The optional native PDF factory (\c pdf) exposes form actions when \c PdfDataProvider is installed.
        Its render and text-extraction actions also require PDFium. Regenerate the provider index after changing
        these installed capabilities. The PDF.co service uses its own factory, \c pdfco.

        @note Without an index recording factory info, a returned factory may not be available, as when the module
        of a known factory is not installed; @ref tryGetFactoryInfoAsData() then returns @ref nothing for it

        @since DataProvider 3.8
    */
    static list<string> listKnownFactories() {
        hash<string, bool> names = (map {$1: True}, DataProvider::listFactories()) ?? {};
        *list<string> indexed = ProviderIndexUtil::getIndexedFactories();
        *hash<string, hash<auto>> factory_info = ProviderIndexUtil::getIndexedFactoryInfoMap();
        if (exists factory_info) {
            # every factory registered when the index was built has info in it
            map names{$1} = True, keys factory_info;
            hash<string, bool> indexed_set = (map {$1: True}, indexed) ?? {};
            map names{$1} = True, keys FactoryMap, !indexed_set{$1};
        } else {
            # the index does not record factory info, or there is no index
            map names{$1} = True, indexed;
            map names{$1} = True, keys FactoryMap;
        }
        return sort(keys names);
    }

    #! Returns the info of the given data provider factory as data, loading its module only if necessary
    /** The info is taken from the registered factory, if the factory is registered in the current process;
        otherwise from the data provider index, if the index records it (see
        @ref ProviderIndexUtil::ProviderIndexUtil::tryGetIndexedFactoryInfo() "ProviderIndexUtil::tryGetIndexedFactoryInfo()"),
        in which case no module is loaded.  When the index records factory info
        (@ref ProviderIndexUtil::ProviderIndexUtil::hasIndexedFactoryInfo() "ProviderIndexUtil::hasIndexedFactoryInfo()")
        or a sandbox governs the caller, no factory module is loaded on demand and @ref nothing is returned on a miss;
        otherwise (trusted caller without indexed factory info, such as when no index is configured or its factory info
        is unreadable) the factory's module is loaded on demand, as with @ref getFactory().

        @param name the factory name
        @param with_type_info if @ref True then more type information is returned, as with
        @ref AbstractDataProviderFactory::getInfoAsData()

        @return the info as returned by @ref AbstractDataProviderFactory::getInfoAsData(), or @ref nothing if the
        factory is unknown or its module cannot be loaded

        @par Example:
        @code{.py}
*hash<auto> info = DataProvider::tryGetFactoryInfoAsData("swagger");
        @endcode

        @note The unique keys in the type descriptions of info from the index are not those of the types in the
        current process; they identify the same type consistently within the info of one factory

        @see listKnownFactories()

        @since DataProvider 3.8
    */
    static *hash<auto> tryGetFactoryInfoAsData(string name, *bool with_type_info) {
        DataProvider::checkRequest();
        *AbstractDataProviderFactory factory;
        {
            factory_cache_lock.enter();
            on_exit factory_cache_lock.exit();
            factory = factory_cache{name};
        }
        if (factory) {
            return factory.getInfoAsData(with_type_info);
        }
        if (*hash<auto> info = ProviderIndexUtil::tryGetIndexedFactoryInfo(name)) {
            # the index holds the info with type information
            return with_type_info ? info : DataProvider::getFactoryInfoWithoutTypeInfo(info);
        }
        # when a provider index with factory info is configured, or a sandbox governs the caller,
        # do not load factory modules on demand for a metadata lookup (qore#9062)
        if (ProviderIndexUtil::hasIndexedFactoryInfo() || SandboxManager::isSandboxed()) {
            return;
        }
        factory = DataProvider::getFactory(name);
        if (factory) {
            return factory.getInfoAsData(with_type_info);
        }
    }

    #! Returns factory info as data without the type information added by getInfoAsData() with type information
    /** @param info the info as returned by @ref AbstractDataProviderFactory::getInfoAsData() with type information

        @return the info as returned by @ref AbstractDataProviderFactory::getInfoAsData() without type information
    */
    private static hash<auto> getFactoryInfoWithoutTypeInfo(hash<auto> info) {
        if (info.provider_info.typeCode() != NT_HASH) {
            return info;
        }
        hash<auto> provider_info = info.provider_info;
        # the members converted by getInfoAsData()
        foreach hash<auto> i in (info.provider_info.pairIterator()) {
            if (i.value.typeCode() != NT_HASH) {
                continue;
            }
            if (i.key =~ /_options/ || i.key == "events" || i.key == "messages") {
                provider_info{i.key} = map {
                    $1.key: $1.value.typeCode() == NT_HASH ? $1.value - "type_info" : $1.value,
                }, i.value.pairIterator();
            } else if (i.key == "expressions") {
                provider_info{i.key} = map {
                    $1.key: $1.value.typeCode() == NT_HASH
                        ? $1.value - ("arg_type_info", "return_type_info")
                        : $1.value,
                }, i.value.pairIterator();
            }
        }
        info.provider_info = provider_info;
        return info;
    }

    #! Refuses a change of a process-wide registry or cache of a standard module to sandboxed code
    /** A process-wide registry of a module (of schemes, handlers, lookups, resolvers, serializers, codecs, schemas or
        types) is used by every caller of the module; code that may not change a process-wide registry
        (@ref Qore::SandboxManager::isProcessWideRegistrationAllowed()
        "SandboxManager::isProcessWideRegistrationAllowed()") therefore cannot register, replace
        or remove its entries, so that one tenant cannot change what the module does for another.  The modules call
        this in every method that changes such a registry; modules register their entries in their initialization,
        which no sandbox governs (see @ref sandbox_module_state).

        @param registry the registry, for the error
        @param what the kind of entry, for the error
        @param name the name of the entry
        @param removal @ref True if the entry is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is sandboxed

        @since DataProvider 3.12
    */
    static checkSharedRegistration(string registry, string what, string name, *bool removal) {
        DataProviderSandboxState::checkSharedRegistration(registry, what, name, removal);
    }

    #! Refuses a change of a process-wide registry or cache of a standard module to restricted code, and the
    #! registration of a value that records the provenance of a sandbox to code that a sandbox governs
    /** The value-aware form of checkSharedRegistration() (see @ref sandbox_process_wide_registries): code that is
        restricted or acts for restricted code is refused, and code that a trusted (governed) sandbox governs (one that
        allows uncontrolled APIs) registers only values that record no sandbox provenance and run no code of a
        sandboxed %Program, which it creates in Qore::SandboxManager::callDetached()
        and which is checked and marked as registered (Qore::SandboxManager::checkProcessWideRegistrationOf()), so
        that a later change of it by the sandbox is checked.  A removal, or a setting that stores no code or object,
        passes @ref nothing.  For code that no sandbox governs it marks nothing
        (Qore::SandboxManager::isProcessWideRegistrationAllowedFor()), so it refuses an object that sandboxed code
        created; registerType() and the other registrations of the catalog accept such a value for code that no
        sandbox governs, and mark it, if it holds nothing that a sandbox governs (qore#6948).

        @param registry the registry, for the error
        @param what the kind of entry, for the error
        @param name the name of the entry
        @param value the value registered, or @ref nothing
        @param removal @ref True if the entry is removed

        @throw DATA-PROVIDER-REGISTRATION-DENIED the change is refused

        @since DataProvider 3.13
    */
    static checkSharedRegistrationOf(string registry, string what, string name, auto value, *bool removal) {
        DataProviderSandboxState::checkSharedRegistrationOf(registry, what, name, value, removal);
    }

    #! Protects the data types and fields a process-wide catalog entry publishes
    /** Call after @ref checkPublication() and destination validation, before storing the entry.
        The native check examines member storage without dispatching to the supplied classes. Every publication walk
        (including trusted builds and builder pre-checks) counts unique graph nodes (lists, hashes, objects, and
        closures/call references) against the 1,000,000-node limit (scalars do not count toward the node limit).
        Action sets sharing a schema or type graph should publish their actions once as a single list via
        @ref DataProviderActionCatalog::registerActions() rather than one action at a time. A refusal leaves the
        previous catalog entry in place. \c SANDBOX-REGISTRATION-BUSY is retryable.

        @param value the value to publish

        @throw DATA-PROVIDER-REGISTRATION-DENIED the value cannot be published
        @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock needed by the publication walk

        @since DataProvider 3.31
    */
    static freezePublishedObjects(auto value) {
        try {
            SandboxManager::freezePublishedObjects(value, PublishedObjectClasses);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-REGISTRATION-ERROR") {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", ex.desc;
            }
            rethrow;
        }
    }

    #! Checks a publication candidate before a registry validates its destination or calls its accessors
    /** The check preserves existing marks. The final publication checks the graph again.

        @param value the publication candidate to check

        @throw DATA-PROVIDER-REGISTRATION-DENIED the value cannot be published
        @throw SANDBOX-REGISTRATION-BUSY another thread holds a lock needed by the check

        @since DataProvider 3.31
    */
    static checkPublication(auto value) {
        try {
            SandboxManager::checkPublication(value);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-REGISTRATION-ERROR") {
                throw "DATA-PROVIDER-REGISTRATION-DENIED", ex.desc;
            }
            rethrow;
        }
    }

    #! Adds a value and the commit that stores it to the publication batch of the output-type callback that runs
    /** When the catalog resolves deferred output types (see
        @ref dataprovider_deferred_output_type_publication), host code calls each callback with a publication batch of
        its own: a shared object that the callback builds a value for (such as a \c RestSchemaActionOperation of the
        RestSchemaActions module that builds its response type) passes the value and the commit that stores it here
        instead of publishing it at once.  The catalog then publishes the value with the output types of the
        callback's application in one publication walk, and runs the commit after that publication succeeded and
        outside the catalog lock.

        The commit is not run if the publication of the batch is refused or stopped, nor if the callback's action was
        resolved, removed or replaced while the callback ran (its values are then left out of the batch): the caller
        must keep its state so that it builds and publishes the value again when it is next asked for it.

        The batch of a callback holds the values of one owner at most: a value whose owner differs from that of a
        value already in the batch is not added (the method returns @ref False, and the caller publishes it itself,
        with its own owner's lock held).  The catalog takes one owner lock at a time to publish a batch, and a walk run
        with one owner's lock held would read the values of the other owner, which that owner's writers (the type
        builds of another REST schema) can change meanwhile (qore#6947).

        When \a owner is given, the value is published with the other values of the batch that name the same owner,
        in one publication walk of their own run with
        @ref DataProvider::PublishedSchemaObject::runPublication() "PublishedSchemaObject::runPublication()" of the
        owner, which also stores the output types of the application if it is the last walk of its batch, and the
        commits run under it; see @ref dataprovider_deferred_output_type_publication.

        @param value the value to publish with the batch
        @param commit the code that stores \a value; called with no arguments after the batch was published, with the
        lock of \a owner held, if given: it must not use the action catalog, whose changes and released values would
        then be delivered and released with that lock held
        @param owner the shared object whose state \a commit changes and whose writers the walk of \a value is to
        exclude (such as the schema that built the value); @ref nothing for none

        @return @ref True if the callback that runs in the current thread has a publication batch, and the value was
        added to it: the caller must neither publish nor store \a value itself; @ref False otherwise (no catalog
        resolution with a batch runs a callback in the thread, a resolution without a batch of its own runs one
        nested in it, the caller is sandboxed, or the batch holds a value of another owner): the caller publishes
        \a value itself

        @since DataProvider 3.31
    */
    static bool deferPublishedObject(auto value, code commit, *PublishedSchemaObject owner) {
        if (exists _dp_pub_batch && !SandboxManager::isSandboxed()) {
            # one owner per batch, whose walk runs with that owner's lock alone (an owner is tested with exists, as the
            # boolean value of an object is read with its member lock, which a writer of the owner can hold)
            if (exists owner) {
                foreach hash<auto> d in (_dp_pub_batch) {
                    if (exists d.owner && d.owner != owner) {
                        return False;
                    }
                }
            }
            push _dp_pub_batch, {
                "value": value,
                "commit": commit,
                "owner": owner,
            };
            return True;
        }
        return False;
    }

    #! Returns the thread-local identifier of the active output-type publication batch, or 0 if none is active
    /** Scoped to the current thread's output-type callback loop; used by schema modules to reuse deferred
        builds across actions of the same batch without exposing unregistered types in shared schema caches
        (qore#6947, qore#8245).

        @param owner optional shared schema object; if given and the active batch already holds a deferred entry
        owned by a different object, returns 0

        @since DataProvider 3.31
    */
    static int getPublicationBatchId(*PublishedSchemaObject owner) {
        if (!exists _dp_pub_batch || SandboxManager::isSandboxed()) {
            return 0;
        }
        if (exists owner) {
            foreach hash<auto> d in (_dp_pub_batch) {
                if (exists d.owner && d.owner != owner) {
                    return 0;
                }
            }
        }
        return _dp_pub_batch_id ?? 0;
    }

    #! Registers a thread-local cleanup callback to run when the active publication batch ends or resets
    /** Called by schema modules that maintain thread-local batch staging state so staged objects are
        deterministically released on every exit, app switch, or callback failure (qore#6947, qore#8245).

        Ignored if the calling thread has no active batch.  An exception that the callback raises is logged as an error
        of the module and does not reach the reader of the output types; the other callbacks run in any case.

        @param cleanup the callback

        @since DataProvider 3.31
    */
    static registerPublicationBatchCleanup(code cleanup) {
        if (exists _dp_pub_batch && !SandboxManager::isSandboxed()) {
            push _dp_pub_batch_cleanups, cleanup;
        }
    }

    #! Returns @ref True if the calling thread holds a lock recorded by PublishedSchemaObject::runWithSchemaLock()
    /** A schema module records its lock only through that method or PublishedSchemaObject::enterSchemaLock() and
        PublishedSchemaObject::leaveSchemaLock(), which are private and whose record ends with the call or the frame
        that made it; code that a sandbox governs cannot call them (a class that sandboxed code declares cannot use the
        private methods of a class that trusted code declared), so it can neither add nor end a record of a thread

        @since DataProvider 3.31
    */
    static bool holdsSchemaLock() {
        return _dp_schema_locks > 0;
    }

    #! Runs code in a registration scope of the calling thread, in which action definitions can name their owner
    /** In the scope, @ref noteRegistrationOwner() records the shared object that the action definitions built for
        an application and action reach (the schema of a \c RestSchemaActionSet of the RestSchemaActions module), and
        the next @ref DataProvider::DataProviderActionCatalog::registerActions() "registerActions()" or
        @ref DataProvider::DataProviderActionCatalog::registerAction() "registerAction()" call of the thread publishes
        the actions with that owner's lock held (see @ref dataprovider_registration_owner).  The record is the
        scope's own: it starts empty, a registration takes and clears it on every exit, and it is discarded when the
        scope ends, also by an exception, so that a definition built and never registered leaves nothing that a
        later registration could apply.  A scope run in a scope has a record of its own; the outer record is
        restored when it ends.

        The catalog runs every deferred initialization (see
        @ref DataProvider::DataProviderActionCatalog::registerLazyAppActions() "registerLazyAppActions()") in a
        scope.

        @param code the code to run; called with no arguments

        @return the value that \a code returns

        @since DataProvider 3.31
    */
    static auto runRegistrationScope(code code) {
        *bool prev_scope = _dp_reg_scope;
        *hash<string, hash<string, PublishedSchemaObject>> prev_owners = remove _dp_reg_owners;
        on_exit {
            _dp_reg_scope = prev_scope;
            _dp_reg_owners = prev_owners;
        }
        _dp_reg_scope = True;
        return code();
    }

    #! Records the owner of an action definition built in the registration scope of the calling thread
    /** Records nothing outside a scope (see @ref runRegistrationScope()) or when the caller is sandboxed.  The
        catalog uses the owner only for the action of the same application and name, and only when every action of
        a list that has an owner names the same one; see @ref dataprovider_registration_owner.

        @param app the application of the action definition
        @param action the name of the action
        @param owner the shared object that the definition reaches and whose writers its publication is to exclude

        @since DataProvider 3.31
    */
    static noteRegistrationOwner(string app, string action, PublishedSchemaObject owner) {
        if (!_dp_reg_scope || SandboxManager::isSandboxed()) {
            return;
        }
        _dp_reg_owners{app}{action} = owner;
    }

    #! Returns True if the calling code may register the given value in a process-wide registry or cache
    /** The value-aware form of mayRegisterShared() (see checkSharedRegistrationOf())

        @param value the value that would be registered, or @ref nothing

        @since DataProvider 3.13
    */
    static bool mayRegisterSharedValue(auto value) {
        return DataProviderSandboxState::mayRegisterSharedValue(value);
    }

    #! Returns True if the calling code may change a process-wide registry or cache of a standard module
    /** @return @ref False if the calling code is sandboxed (see checkSharedRegistration())

        @since DataProvider 3.12
    */
    static bool mayRegisterShared() {
        return DataProviderSandboxState::mayRegisterShared();
    }

    #! Runs the build of a process-wide cache whose content depends only on library code, as library code for any caller
    /** A module that keeps the data types that it builds for every caller in a process-wide (static) cache, and
        freezes them (see AbstractDataProviderType::freeze()), builds them in a call that the first caller made: for a
        caller that a sandbox governs, the types and fields built belong to that caller's tenant (qore#8966), which
        @ref AbstractDataProviderType::freeze() "freeze()" refuses to share, so a domain tenant's call never fills the
        cache, and the module cannot be used by domain tenants until code that no sandbox governs fills it first
        (qore#8971).  This method runs the build as library code instead, so that the caller's sandbox neither owns
        nor records itself in what the cache keeps, and every caller gets the same shared types, whichever caller
        needed them first.

        The rule (qore#8245): a cache whose content depends only on the code of the library, with no input from the
        caller (constants, the module's own metadata, a document that trusted code published), is built here.  What the
        caller supplies (a schema, a type, options, a connection or its data) never is: library code would act on the
        caller's data with no sandbox, and the types are the caller's, not every caller's; they are built for the
        caller (see AbstractDataProviderType::runTenantTypeBuild() for the schema modules).  The callback validates
        its arguments against the module's own data, builds into local variables, and publishes the result in one
        store under a lock that it takes, keeping the value that another thread stored first, so that a failed build
        or a lost race leaves no partial cache.

        For a caller that no sandbox governs and that is not restricted, \a build runs directly.  Otherwise the
        build runs through \a capability, a capability that the module created when it was initialized with
        @ref Qore::SandboxManager::createTrustedBuildCall() "SandboxManager::createTrustedBuildCall()", the only way
        for code that a sandbox with an isolation domain governs, or restricted code, to run a build as library code;
        its callback is \a build.  Without a capability, a caller that a trusted sandbox without an isolation domain
        governs runs \a build in @ref Qore::SandboxManager::callDetached() "SandboxManager::callDetached()", which
        refuses restricted code and code that a sandbox with an isolation domain governs.  For such a caller without
        a capability the build fails with \c DATA-PROVIDER-LIBRARY-BUILD-ERROR, which names \a capability_error (the
        reason that the module could not create the capability), if the module gives one; otherwise \a build runs as
        the caller's code, and fails closed there (as before).  The module must therefore record why
        its capability could not be created (it can fail if the code that loaded the module first cannot create
        one), and not hide it.

        A build that the caller can start for many keys (a module whose library-only key space is large, such as the
        APIs of a catalog) keeps what it builds for the life of the process, and the memory is charged to no caller
        (see @ref Qore::SandboxManager::createTrustedBuildCall() "createTrustedBuildCall()"): the module bounds the key
        space by its own data (the callback accepts only keys of that data), so the total is bounded by it, not by
        the callers.

        @param capability the capability that the module created for \a build, or @ref nothing
        @param build the build, a callback of the module's own code, which takes no code or object of the caller
        @param args the arguments for \a build; library data only, looked up by \a build in the module's own data
        @param capability_error why the module could not create \a capability, if it could not; @ref nothing if it
        did or if the module does not record it

        @return the value that \a build returns

        @throw DATA-PROVIDER-LIBRARY-BUILD-ERROR the caller can run the build only through a capability, which the
        module could not create (the message names \a capability_error)

        @since DataProvider 3.22

        @par Example:
        @code{.py}
class MyProvider {
    private:internal {
        # created when the module is initialized, before any caller's code runs; the reason is kept if it fails
        static *string build_error;
        static *code type_build = MyProvider::initBuild(\MyProvider::buildType());
        static hash<string, AbstractDataProviderType> types;
        static Mutex lck();
        const Names = ("a", "b");
    }

    static AbstractDataProviderType getType(string name) {
        return types{name} ?? cast<AbstractDataProviderType>(DataProvider::runLibraryBuild(type_build,
            \MyProvider::buildType(), (name,), build_error));
    }

    private:internal static *code initBuild(code callback) {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall", callback);
        } catch (hash<ExceptionInfo> ex) {
            build_error = sprintf("%s: %s", ex.err, ex.desc);
        }
    }

    private:internal static AbstractDataProviderType buildType(string name) {
        # the only input is the name, which is checked against the module's own data
        if (!inlist(name, Names)) {
            throw "MY-ERROR", sprintf("unknown type %y", name);
        }
        AutoLock al(lck);
        # the first value stored is kept
        return types{name} ?? (types{name} = MyProvider::makeFrozenType(name));
    }
}
        @endcode
    */
    static auto runLibraryBuild(*code capability, code build, *softlist<auto> args, *string capability_error) {
        bool governed = SandboxManager::isSandboxed();
        bool restricted = SandboxManager::isRestricted();
        if (!governed && !restricted) {
            return call_function_args(build, args);
        }
        if (capability) {
            return call_function_args(capability, args);
        }
        if (governed && !restricted) {
            # SandboxManager::callDetached() refuses code that a sandbox with an isolation domain governs, and a
            # sandbox that more than one domain governs: it fails closed
            bool domain = True;
            try {
                domain = boolean(SandboxManager::getCallerIsolationDomain());
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "SANDBOX-ISOLATION-ERROR") {
                    rethrow;
                }
            }
            if (!domain) {
                return SandboxManager::callDetached(build, args);
            }
        }
        if (capability_error) {
            throw "DATA-PROVIDER-LIBRARY-BUILD-ERROR", sprintf("the build cannot run as library code for a caller that "
                "a sandbox with an isolation domain governs, or for restricted code, as the module could not create "
                "its build capability: %s", capability_error);
        }
        return call_function_args(build, args);
    }

    #! Registers the host callback that returns the per-tenant data provider type cache (qore#10127)
    /** Tenant-isolated code (sandboxed, tenant-isolated, with exactly one isolation domain) then sees, through
        @ref DataProvider::DataProvider::getTypeCache() "getTypeCache()" and the other type reads, a read-only view of
        the per-tenant cache the callback returns and of the built-in types only (see
        @ref DataProvider::DataProvider::markBuiltinTypes() "markBuiltinTypes()"); these reads do not show it the
        host-owned, non-built-in entries of the process-wide cache.  The information of an action contains the types
        of its options and of its output, also types of the host that are not marked.  The callback returns a live,
        host-owned @ref DataProvider::DataProviderTypeCache "DataProviderTypeCache" (it may return the process-wide
        cache itself) or @ref nothing; the library calls no mutator on it and freezes the type objects it exposes where
        it may (see @ref DataProvider::DataProviderTypeReadView "DataProviderTypeReadView"). May be set only once; the
        host sets it before the first tenant-isolated type read, so that no tenant-isolated caller sees the
        process-wide cache before the per-tenant store is in place.

        @param callback the callback; it is called on the thread of the tenant-isolated reader, with that reader's
        isolation domain, and must return that tenant's cache

        @note A type read that the callback makes while it runs is answered from the process-wide cache only when the
        callback's own code is not in a module.  A callback whose own code is in a module sees only the types that are
        visible for the tenant-isolated caller (the built-in types), because the library asks for the nearest calling
        frame that is not a module's (see
        @ref DataProvider::DataProvider::getCallerTypeView() "getCallerTypeView()").  A host that builds the tenant
        cache in a module callback must therefore take the process-wide cache with
        @ref DataProvider::DataProvider::getTypeCache() "getTypeCache()" beforehand, from non-sandboxed code (outside
        the callback), and build the tenant cache from it; reading inside the callback would give an incomplete cache
        with no error (qore#10127)

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code, or the callback
        records the provenance of a sandbox or runs the code of a sandboxed Program (qore#10127)
        @throw DATA-PROVIDER-TENANT-TYPE-CACHE-ERROR the callback has already been set

        @since DataProvider 3.76
    */
    static setTenantTypeCache(code<*DataProviderTypeCache()> callback) [dom=PROCESS_CONTROL] {
        DataProvider::checkNotRestricted("set the tenant data provider type cache callback", callback);
        # the check and the set are done under the lock so that two concurrent calls cannot both pass the check and
        # the second silently replace the first tenant type-cache callback (qore#10127)
        AutoLock al(tenant_type_cache_lock);
        if (exists tenant_type_cache_callback) {
            throw "DATA-PROVIDER-TENANT-TYPE-CACHE-ERROR", "the tenant data provider type cache callback has "
                "already been set";
        }
        tenant_type_cache_callback = callback;
    }

    #! Marks the types at the given paths as built-in types visible to tenant-isolated code (qore#10127)
    /** Built-in types are the types that every tenant-isolated caller sees, in addition to its own per-tenant types
        (see @ref DataProvider::DataProvider::setTenantTypeCache() "setTenantTypeCache()").  The type reads do not
        show a type to tenant-isolated code until it is marked here by the host module that registers it, also if the
        host forgets to mark it (qore#10127); the information of an action contains the types of its options and of its
        output, marked or not.  The mark sits on the registered entry: replacing, removing or registering a type again
        at a marked path loses the mark, and the host marks the new type again.

        @param paths the \c "/" separated paths of the types to mark

        @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code (qore#10127)
        @throw DATA-PROVIDER-REGISTRATION-DENIED a sandbox governs the calling code, or it acts for sandboxed code: a
        built-in mark changes what every tenant sees and is refused as any change to the process-wide cache is
        (qore#10127)
        @throw PROVIDER-ERROR no data provider type is registered at one of the paths

        @note the paths are marked in order and the marking is not atomic: if a \c PROVIDER-ERROR is thrown for a path
        with no registered type, the paths before it in the list are already marked and stay marked.  This is safe: a
        built-in mark only widens what tenant-isolated code may see (to host-chosen types), so a partial application
        never hides a type that was visible nor exposes a type the host did not name; the host fixes the offending path
        and calls this again for the rest (qore#10127)

        @since DataProvider 3.76
    */
    static markBuiltinTypes(list<string> paths) [dom=PROCESS_CONTROL] {
        # restricted code, and trusted code acting for restricted code, is refused here; sandboxed code, and trusted
        # code acting for it, is refused in the cache (type_cache.markBuiltin() -> checkChange()).  Trusted deferred
        # initialization is exempt from the restricted-code gate, as registerType() is (see its inTrustedDeferredInit()
        # case): a host that registers its types in a deferred init, run on a governed reader's thread, and marks them
        # built-in in the same init would otherwise register but fail to mark.  The cache's own sandbox check still
        # applies (qore#10127)
        if (!DataProviderSandboxState::inTrustedDeferredInit()) {
            DataProvider::checkNotRestricted("mark built-in data provider types", NOTHING);
        }
        map type_cache.markBuiltin($1), paths;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the per-tenant read view of the type cache for the calling code, or @ref nothing to use the
    #! process-wide cache directly (qore#10127)
    /** Code that is not sandboxed, and sandboxed code that is not tenant-isolated (\c QSEL_CODE_SAFETY, which runs
        the main system interfaces and must see the process-wide types), uses the process-wide cache.  A
        tenant-isolated caller with exactly one isolation domain sees a read view of the per-tenant cache the host
        callback returns (if any) and the built-in types; with no domain or several domains, or if the callback is
        not set or throws, it sees the built-in types only and the callback is not called (fails closed).

        Trusted deferred initialization (see @ref DataProvider::DataProvider::deferStaticInit() "deferStaticInit()")
        uses the process-wide cache, as registerType() does: it registers and reads for everybody, so what it registers
        never holds one tenant's type and a host type it reads is not hidden from it (qore#10127).
    */
    private:internal static *DataProviderTypeReadView getCallerTypeView() {
        if (DataProviderSandboxState::inTrustedDeferredInit()) {
            # trusted deferred initialization registers and reads for everybody, as registerType() does (see its
            # inTrustedDeferredInit() case): it uses the process-wide cache, not a per-tenant view, so a type it
            # registers never holds one tenant's type and a host type it reads is not hidden from it (qore#10127)
            return;
        }
        if (!SandboxManager::isSandboxed() || !SandboxManager::isTenantIsolated()) {
            # not sandboxed, or sandboxed only for code safety (QSEL_CODE_SAFETY): the process-wide cache is used.
            # isTenantIsolated() fails closed - sandboxed code that no manager governs is isolated - so such code
            # does not reach the process-wide cache here but the built-in-only view below (qore#10127)
            return;
        }
        if (_dp_in_tenant_type_callback) {
            # a read made while the host callback runs.  The callback is host-owned, trusted code, so its own reads
            # reach the process-wide cache and the callback is not called again for them.  But if the callback calls
            # into a sandboxed Program (for example to let the tenant register its own types), that code must not
            # reach the process-wide cache: it gets the built-in types only, through a view with no per-tenant cache,
            # and the callback is still not called again for it.  isCallingCodeSandboxed() distinguishes the two by
            # the calling frames and sees through this module's own frames, as inTrustedDeferredInit() relies on.
            # Because it asks for the nearest frame that is not a module's, a callback whose own code is in a module is
            # seen as the tenant-isolated caller below it and takes this built-in-only branch too; such a host must
            # capture the process-wide cache with getTypeCache() before the callback (from non-sandboxed code) and
            # build the tenant cache from it rather than read inside the callback (see setTenantTypeCache()) (qore#10127)
            if (SandboxManager::isCallingCodeSandboxed()) {
                return new DataProviderTypeReadView(type_cache, NOTHING);
            }
            return;
        }
        if (!exists tenant_type_cache_callback) {
            # the host has not opted in to a per-tenant type store: the process-wide cache is used unchanged, as
            # before (sandboxed code still cannot change it; see checkSharedRegistration()) (qore#10127)
            return;
        }
        *string domain;
        try {
            # a single isolation domain returns its value; several or mixed domains throw (fail closed to built-in
            # types only)
            domain = SandboxManager::getCallerIsolationDomain();
        } catch (hash<ExceptionInfo> ex) {
            domain = NOTHING;
        }
        *DataProviderTypeCache tenant;
        # copy the callback to a local so the parser reads a closure call, not a call to a function of this
        # name (qore#10127)
        *code<*DataProviderTypeCache()> cb = tenant_type_cache_callback;
        if (exists domain) {
            # set the reentrancy guard around the callback so a type read it makes uses the process-wide cache
            # directly instead of recursing into the callback (qore#10127)
            _dp_in_tenant_type_callback = True;
            on_exit {
                remove _dp_in_tenant_type_callback;
            }
            try {
                tenant = cb();
            } catch (hash<ExceptionInfo> ex) {
                if (_dp_caller_end_errors{ex.err}) {
                    # a thread-stop, program-interrupt or sandbox-limit exception ends the calling thread or its
                    # Program: it must propagate, never be swallowed by this fail-closed path (qore#10127)
                    rethrow;
                }
                # any other callback failure falls closed: the caller sees the built-in types only.  A
                # host-visible diagnostic is deliberately not emitted here: this runs on the tenant-isolated
                # caller's thread, where terminal or file I/O may be refused by the sandbox (qore#10127)
                tenant = NOTHING;
            }
        }
        return new DataProviderTypeReadView(type_cache, tenant);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the data provider cache
    /** The cache is process-wide, unless the calling code is tenant-isolated: it then gets a read-only, per-tenant
        view (see @ref DataProvider::DataProviderTypeReadView "DataProviderTypeReadView"); sandboxed code cannot
        change the process-wide cache (see checkSharedRegistration()) (qore#10127)
    */
    static DataProviderTypeCache getTypeCache() {
        return DataProvider::getCallerTypeView() ?? type_cache;
    }

    #! Register a new data provider type
    /** @param path a \c "/" separated path for the type; this is the lookup index
        @param type the new data provider type

        @throw PROVIDER-ERROR the given provider has already been registered
        @throw DATA-PROVIDER-REGISTRATION-DENIED the type holds a type or field that code a sandbox governs created,
        which cannot be marked as a shared object (qore#7740); or the calling code is restricted or acts for
        restricted code, or a sandbox governs it and the type records the provenance of a sandbox or runs the code of a
        sandboxed Program (create it in Qore::SandboxManager::callDetached(); qore#7745); or the publication of the
        type was refused, also because another thread holds a lock of an object that it reaches (since %DataProvider
        3.14)

        @note
        - types are stored based on the path provided which may differ from their type names (which may be generic
          and therefore not suitable for indexing)
        - every caller of the process-wide cache gets the type, so a type that code no sandbox governs registers is
          frozen (see AbstractDataProviderType::freeze()): sandboxed code cannot change or delete it, or the types
          and fields that it holds, also those added to it later (qore#7728); it is then published (see
          @ref sandbox_published_objects), which registers it process-wide and gives the shared mark to every type
          and field that it reaches (qore#8245)
    */
    static registerType(string path, AbstractDataProviderType type) [dom=PROCESS_CONTROL] {
        # a type path taken by restricted code would be denied to the module that owns it; the type cache publishes
        # the type (see DataProviderTypeEntry::freezeShared())
        try {
            DataProviderSandboxState::checkPublicationOf("data provider type", path, type);
            # the type is walked as its publication walks it before the type cache runs any of its code, also for
            # code that a trusted sandbox governs, whose registration runs detached (qore#6947)
            if (!DataProviderSandboxState::inTrustedDeferredInit()
                    && !DataProviderSandboxState::inCheckedRegistration()) {
                DataProviderSandboxState::checkPublishable("data provider type", path, type);
            }
        } catch (hash<ExceptionInfo> ex) {
            SandboxPublication::explainRefusal(type, "type", ex);
            rethrow;
        }
        # code that a trusted (governed) sandbox governs: the registration runs detached from it (qore#7745)
        if (DataProviderSandboxState::detachRegistration()) {
            DataProviderSandboxState::runRegistration(sub () { DataProvider::registerType(path, type); });
            return;
        }
        try {
            type_cache.registerType(path, type, NOTHING, True);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DATA-PROVIDER-REGISTRATION-DENIED") {
                SandboxPublication::explainRefusal(type, "type", ex);
                rethrow;
            }
            if (ex.err == "TYPE-ERROR") {
                # check if type is being re-registered after module injection
                if (!DataProvider::checkInjection(type, type_module_map)) {
                    throw "PROVIDER-ERROR", sprintf("provider type %y has already been registered", path);
                }
            } else {
                rethrow;
            }
        }

        {
            *string module_name = Class::getClass(type).getModuleName();
            if (exists module_name) {
                type_module_map{type.className()} = module_name;
            }
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or @ref nothing if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields

        @return the given data provider type; @ref NOTHING is returned if the type cannot be resolved

        @throw PROVIDER-ERROR the caller is governed by a sandbox and the path is in a type module of
        @ref TypeMap that is not loaded: sandboxed code loads no type module on demand (qore#9062)

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    static *AbstractDataProviderType getType(string path) {
        DataProvider::checkRequest();
        if (*DataProviderTypeReadView view = DataProvider::getCallerTypeView()) {
            # tenant-isolated code sees only its own types and the built-in types, and loads no type module on demand
            return view.getType(path);
        }
        return type_cache.getTypeImpl(path, False, \DataProvider::tryLoadTypeFromPath());
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given data provider type or throws an exception if not present
    /** @param path a \c "/" separated path for the type; trailing path elements can be a path into fields

        @return the given data provider type; an exception is thrown if the data provide is unknown

        @throw PROVIDER-ERROR the given data provider type path is unknown, or the caller is governed by a sandbox and
        the path is in a type module of @ref TypeMap that is not loaded (qore#9062)

        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    static AbstractDataProviderType getTypeEx(string path) {
        DataProvider::checkRequest();
        if (*DataProviderTypeReadView view = DataProvider::getCallerTypeView()) {
            # tenant-isolated code sees only its own types and the built-in types, and loads no type module on demand
            return view.getTypeEx(path);
        }
        return type_cache.getTypeImpl(path, True, \DataProvider::tryLoadTypeFromPath());
    }

    # process-wide registry getter (qore#8245)
    #! Returns the root type entry
    static DataProviderTypeEntry getTypeRoot() {
        if (*DataProviderTypeReadView view = DataProvider::getCallerTypeView()) {
            return view.getRoot();
        }
        return type_cache.getRoot();
    }

    #! Locks all types
    /** @throw DATA-PROVIDER-CALLBACK-ERROR the caller is restricted or acts for restricted code (qore#7745)
        @throw LOCK-ERROR the calling thread holds the read lock of the type cache (see
        DataProviderTypeCache::lockAll())

        @note The types are locked under the type cache's write lock, so the call waits while another thread holds it
        (qore#8950)
    */
    static lockAllTypes() [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("lock all types", NOTHING);
        type_cache.lockAll();
    }

    #! Returns a list of registered data provider type paths
    /**
        @note types are stored based on the path provided which may differ from their type names (which may be generic
        and therefore not suitable for indexing)
    */
    static *list<string> listTypes() {
        if (*DataProviderTypeReadView view = DataProvider::getCallerTypeView()) {
            return view.listTypes();
        }
        return type_cache.listTypes();
    }

    #! Registers all known data provider factories
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox
    */
    static registerKnownFactories() [dom=PROCESS_CONTROL] {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot register known data provider factories; bulk factory module loading is "
                "restricted to trusted host code";
        }
        # load known modules
        map DataProvider::tryLoad($1, True), FactoryModuleList;
    }

    #! Registers all known data provider factories and returns every structured module-loading failure
    /** Unlike @ref registerKnownFactories(), this API does not reduce failures to optional debug logging. Healthy
        factory modules remain registered, while callers deciding whether a discovery result is authoritative can
        reject the complete attempt if this result is nonempty.

        @return every failed built-in factory module in stable module-name order; an empty list means that all known
            factory modules loaded successfully

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox

        @since DataProvider 3.8
    */
    static list<hash<DataProviderFactoryModuleLoadFailureInfo>>
            registerKnownFactoriesWithReport() [dom=PROCESS_CONTROL] {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot register known data provider factories; bulk factory module loading is "
                "restricted to trusted host code";
        }
        list<hash<DataProviderFactoryModuleLoadFailureInfo>> failures
            = new list<hash<DataProviderFactoryModuleLoadFailureInfo>>();
        foreach string module_name in (sort(FactoryModuleList)) {
            try {
                DataProvider::tryLoad(module_name, True, True);
            } catch (hash<ExceptionInfo> ex) {
                failures += <DataProviderFactoryModuleLoadFailureInfo>{
                    "module": module_name,
                    "error": ex.err,
                    "description": ex.desc,
                    "argument": ex.arg,
                };
            }
        }
        return failures;
    }

    #! Returns a descriptive string for the given expression
    /** @param exp the expression to describe
        @param emap the expression map to use; by default, @ref DataProviderGenericExpressions is used

        @return a descriptive string for the given expression

        @throw INVALID-EXPRESSION an expression was not found in the expression map, or the expression has more than
        @ref DpqlMaxExpressionLevels levels (since %DataProvider 3.51)

        @since DataProvider 3.3
    */
    static string renderExpression(hash<DataProviderExpression> exp,
            *hash<string, hash<DataProviderExpressionInfo>> emap = DataProviderGenericExpressions) {
        DpqlParser::checkLevels("INVALID-EXPRESSION", exp);
        return renderExpressionIntern(exp, emap);
    }

    #! Returns a descriptive string for an expression whose levels have been checked
    private static string renderExpressionIntern(hash<DataProviderExpression> exp,
            *hash<string, hash<DataProviderExpressionInfo>> emap) {
        string str;
        *hash<DataProviderExpressionInfo> info = emap{exp.exp};
        if (!info) {
            throw "INVALID-EXPRESSION", sprintf("Expression %y not found in expression map", exp.exp);
        }
        /* A `value` expression IS its literal.
        
           It carries no symbol, so the generic operator path below rendered every one of them
           with a leading space (`" 0"`, `" \"x\""`), and rendered an explicit null as a single
           space and nothing else - a blank where the author had written something. Typing `null`
           into the text editor produces exactly this expression, so "no value" was the one
           literal the description could not state. */
        if (exp.exp == DP_EXPR_VALUE && exp.args.size() == 1) {
            auto literal = exp.args[0];
            return (!exists literal || literal.typeCode() == NT_NULL)
                ? "null"
                : renderExpressionArg(literal, emap, info.arg_info[0], DPQL_PREC_OR + 1);
        }
        # an accessor or a wildcard on a field reference is described as the DPQL serializer writes it
        # (@orders[*].id), so that the description and the DPQL read the same
        if (*string accessors = DpqlSerializer::accessorForm(exp)) {
            return accessors;
        }
        if (info.type == DET_Function) {
            # a call's arguments are delimited by the call's own parentheses and commas, so nothing
            # inside them can be misread, except a prefix operator, which reads the commas after it as its
            # own: the same rule the DPQL serializer uses for argument lists
            list<string> args = ();
            for (int i = 0; i < exp.args.size(); ++i) {
                args += renderExpressionArg(exp.args[i], emap, info.arg_info[i],
                    DpqlSerializer::getListElementContext(i, exp.args.size()));
            }
            str = sprintf("%s(%s)", info.name, args.join(", "));
        } else if (info.render_template) {
            str = renderExpressionTemplate(info, exp, emap);
        } else {
            # Parentheses by the same rule the DPQL serializer uses, so that the description of an
            # expression and the DPQL for it agree about which grouping the author wrote. Rendering
            # every nested operator in parentheses is always CORRECT, but it states something they
            # did not write: `1 + 2 + 3` came back as `(1 + 2) + 3`, an artefact of the tree being
            # left-nested rather than anything about the expression.
            if (exp.args.size() == 1) {
                string rendered = renderExpressionArg(exp.args[0], emap, info.arg_info[0],
                    DpqlSerializer::getOperandContext(exp.exp, 0, exp.args[0]));
                # no symbol, no separator: a prefix operator that has nothing to prefix with must
                # not announce itself with a space
                str = info.symbol.val() ? sprintf("%s %s", info.symbol, rendered) : rendered;
            } else {
                list<string> args = ();
                for (int i = 0; i < exp.args.size(); ++i) {
                    args += renderExpressionArg(exp.args[i], emap, info.arg_info[i],
                        DpqlSerializer::getArgumentContext(exp.exp, i));
                }
                str = args.join(" " + info.symbol + " ");
            }
        }
        return str;
    }

    #! Converts a float to a number through its decimal representation with 15 significant digits
    /** A float cannot hold most decimal fractions exactly: \c 1.19 is stored as the nearest binary value,
        \c 1.18999999999999994670929481799248605966567993164062.  Converting it to a number with
        @ref Qore::number() "number()" keeps 17 significant digits of that value (\c 1.1899999999999999), so
        arithmetic with numbers shows the difference: <tt>2125n * 1.19</tt> is \c 2528.7499999999997875.

        This conversion uses the value's decimal representation with 15 significant digits instead, the precision
        of a double (\c DBL_DIG): every decimal value with at most 15 significant digits is converted to a float and
        back to the same 15 digits.  So the number given for a float written with at most 15 significant digits is
        the number that the same digits give as a number literal: <tt>floatToNumber(1.19) == 1.19n</tt>, and
        <tt>2125n * floatToNumber(1.19) == 2125n * 1.19n</tt> (\c 2528.75).

        A float's digits after the 15th significant digit are lost; a double cannot hold them exactly anyway.
        Numbers are binary floating-point values with a larger precision, not decimal values, so a number
        literal such as \c 1.19n is itself the binary value nearest to the decimal value.

        See @ref dpql_number_float "Numbers and Floats" for arithmetic in expressions.

        @param f the float to convert

        @return the number for the float's 15 significant digits; NaN and infinity are converted as with
        @ref Qore::number() "number()"

        @par Example:
        @code{.py}
number n = DataProvider::floatToNumber(1.19);
# n == 1.19n
        @endcode

        @see @ref dpql_number_float "Numbers and floats in DPQL"

        @since DataProvider 3.9
    */
    static number floatToNumber(float f) {
        # NaN is not equal to itself
        if (f != f || f == @inf@ || f == -@inf@) {
            return number(f);
        }
        return number(sprintf("%.15g", f));
    }

    #! Returns the text of a float that is read back as the same float
    /** The string conversion of a float has nine significant digits, so \c 123456789.12 and \c 123456789.13 have the
        same text.  This text has as many digits as the float needs, up to 17; a float that the string conversion
        writes exactly has the text of the string conversion.  The text does not depend on the locale.

        @param f the float

        @return the text, which can have an exponent; NaN and infinity are written as by the string conversion

        @par Example:
        @code{.py}
string text = DataProvider::getFloatText(123456789.12);
# text == "123456789.12"
        @endcode

        @see
        - @ref getDecimalFloatText()
        - @ref getNumberText()

        @since DataProvider 3.44
    */
    static string getFloatText(float f) {
        string text = f.toString();
        # NaN is not equal to itself, and an infinite value minus itself is NaN
        if (f - f != 0.0 || text.toFloat() == f) {
            return text;
        }
        foreach string format in ("%.15g", "%.16g") {
            text = sprintf(format, f);
            if (text.toFloat() == f) {
                return text;
            }
        }
        # 17 significant digits are enough for every float
        return sprintf("%.17g", f);
    }

    #! Returns True if a text is a decimal number with its separators where the given number format puts them
    /** @ref Qore::parse_number() "parse_number()" and the functions like it remove every thousands separator, wherever
        it is, and stop at the first character that they cannot use, so with the format \c ".," the text \c "1.5" gives
        15, and \c "1,2,3" gives 1.2.  This method returns @ref False "False" for both.

        @param text the text; there can be white space around the number
        @param format the number format: the thousands separator, optionally followed by the decimal separator (default:
        \c ".") and characters that are ignored here (ex: \c ".," or \c ".,2")

        @return @ref True "True" if the text has decimal digits with an optional sign, fraction and exponent and
        nothing else; if there are thousands separators, the last group before the decimal separator must have three
        digits and every other group one to three (ex: \c "1.234.567,89" with \c ".," and \c "12,34,567.89" with
        \c ",."); there can be none in the fraction or in the exponent

        @note A point is refused if it is none of the separators (ex: \c "1.5" with the format \c " ,"), also by the
        soft numeric types; the \c float and \c number fields of the readers in @ref csvutilintro "CsvUtil" and
        @ref fixedlengthutilintro "FixedLengthUtil" take such a text as a number with a decimal point

        @par Example:
        @code{.py}
bool ok = DataProvider::isFormattedNumber("1.234,5", ".,");
# ok == True
        @endcode

        @since DataProvider 3.69
    */
    static bool isFormattedNumber(string text, string format) {
        string decimal = format.length() > 1 ? format[1] : ".";
        # a character that is in no number stands for the thousands separator in the regular expression
        if (text.find("\001") >= 0) {
            return False;
        }
        if (format.length()) {
            string thousands = format[0];
            if (thousands == " " || thousands == "\t") {
                # any white space can be around the number; trim() would remove zero bytes, too
                text =~ s/^\s+|\s+$//g;
            }
            text = replace(text, thousands, "\001");
        }
        if (decimal != ".") {
            if (text.find(".") >= 0) {
                return False;
            }
            text = replace(text, decimal, ".");
        }
        if (text !~ /^\s*[-+]?([0-9][0-9\x01]*(\.[0-9]*)?|\.[0-9]+)([eE][-+]?[0-9]+)?\s*$/) {
            return False;
        }
        # the last group of digits before the decimal separator has three digits, and the others have one to three
        return text.find("\001") < 0 || text =~ /^\s*[-+]?([0-9]{1,3}\x01)+[0-9]{3}([.eE\s]|$)/;
    }

    #! Returns the text of a float for a query or a filter that compares it with a decimal number
    /** The text is that of getFloatText(), except that a whole float whose text would have rounded digits is written
        with the digits of its exact value: \c 100000000000000016.0 is read back as the same float from
        \c 100000000000000020, the text with 17 significant digits, but as a decimal number that is another value.

        @param f the float

        @return the text, which can have an exponent; NaN and infinity are written as by the string conversion

        @par Example:
        @code{.py}
string text = DataProvider::getDecimalFloatText(100000000000000016.0);
# text == "100000000000000016"
        @endcode

        @see @ref getFloatText()

        @since DataProvider 3.44
    */
    static string getDecimalFloatText(float f) {
        string text = DataProvider::getFloatText(f);
        # every float from 2^53 on is a whole number, and one below it has all its whole digits in the text
        # an infinite value is equal in both forms, and NaN is not compared as true
        if (abs(f) >= 9007199254740992.0) {
            string whole = sprintf("%.0f", f);
            if (number(text) != number(whole)) {
                return whole;
            }
        }
        return text;
    }

    #! Returns the text of an arbitrary-precision number that is read back as the same number
    /** The string conversion of a number drops the last digits after many zeros or nines: it writes
        \c 5.00000000000000001n as \c "5".  This text has the fewest digits that are read back as the same number; a
        number that the string conversion writes exactly has the text of the string conversion.

        The result of a calculation can have a rounding error in its last binary digits, so that no shorter text is
        read back as the same number: <tt>1.1n - 1</tt> is not equal to \c 0.1n.  Such a number is written with
        36 or 37 digits, without zeros at the end, and differs from its text by no more than one part in 10^36.

        @param n the number

        @return the text, which can have an exponent; NaN and infinity are written as by the string conversion

        @throw NUMBER-TEXT-ERROR no text is near enough to the number

        @par Example:
        @code{.py}
string text = DataProvider::getExactNumberText(5.00000000000000001n);
# text == "5.00000000000000001"
        @endcode

        @see @ref getNumberText()

        @since DataProvider 3.44
    */
    static string getExactNumberText(number n) {
        string text = n.toString();
        # NaN and an infinite value minus itself are not zero
        if (n - n != 0n || number(text) == n) {
            return text;
        }
        # the decimal digits that the precision of the number holds; "%g" writes no zeros at the end
        text = sprintf("%." + max(1, (n.prec() * 0.30103).toInt() - 1) + "g", n);
        if (number(text) == n) {
            return text;
        }
        # 37 digits differ from the number by no more than half a part in 10^36
        number error = abs(n) * 1e-36n;
        foreach string format in ("%.36g", "%.37g") {
            text = sprintf(format, n);
            if (abs(number(text) - n) <= error) {
                return text;
            }
        }
        throw "NUMBER-TEXT-ERROR", sprintf("a number with a precision of %d bits has no text that is read back",
            n.prec());
    }

    #! Returns a value as given if its conversion to the type of a field has changed the number
    /** For example, the conversion of \c 1234567890123456.12n to a float, of the integer \c 9007199254740993 to a
        float, and of \c 5.5 to an integer give other numbers.  A condition or a record with the converted value would
        have a value that was not given.

        The digits given are never replaced by those of a float: \c number(0.1) is \c 0.10000000000000001n and stays so,
        as a query for a decimal field would find another number.  A comparison with a float in memory finds the float
        \c 0.1 with it.

        @param value the value given
        @param converted the value after the conversion

        @return \a converted if it is not a number, is the number given, or is a float with a text that has the digits
        given; otherwise the number given: a string is
        returned as an arbitrary-precision number, or without the white space around it if the string conversion of
        that number would lose digits or if no number can hold it, any other value as it is.  A float that was
        converted to a string with fewer digits than it needs is returned as the text of getFloatText().  The elements
        of lists of the same size are processed in the same way.

        @par Example:
        @code{.py}
auto val = DataProvider::getUnroundedValue(1234567890123456.12n, 1234567890123456.12n.toFloat());
# val == 1234567890123456.12n
        @endcode

        @since DataProvider 3.44
    */
    static auto getUnroundedValue(auto value, auto converted) {
        switch (converted.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                break;

            case NT_STRING:
                return value.typeCode() == NT_FLOAT && converted == value.toString()
                    ? DataProvider::getFloatText(value)
                    : converted;

            case NT_LIST: {
                # a soft list type makes a list of a single value
                list<auto> values = value.typeCode() == NT_LIST ? value : (value,);
                if (values.size() != converted.size()) {
                    return converted;
                }
                list<auto!> rv = ();
                foreach auto elem in (converted) {
                    push rv, DataProvider::getUnroundedValue(values[$#], elem);
                }
                return rv;
            }

            default:
                return converted;
        }
        switch (value.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                break;

            case NT_STRING:
                value = trim(value);
                # an empty string has no number; the type decides what it is
                if (!value.val()) {
                    return converted;
                }
                break;

            default:
                return converted;
        }
        # NaN, infinity, and a number outside the range of a float have no text
        *string text = DataProvider::getNumberText(value);
        if (text === DataProvider::getNumberText(converted) && (text || !DataProvider::isOutsideFloatRange(value))) {
            return converted;
        }
        if (value.typeCode() == NT_STRING) {
            if (!DataProvider::isNumberText(value) || DataProvider::isOutsideNumberRange(value)) {
                return value;
            }
            number n = number(value);
            # the string conversion writes the number in JSON and for a database
            return number(n.toString()) == n ? n : value;
        }
        return value;
    }

    #! Returns @ref True if a number is finite and not zero, but is zero or infinite as a float
    /** @param value an arbitrary-precision number, or a string with a number; any other value is in the range

        @return @ref True for numbers such as \c 1e400n and \c "1e-400"

        @since DataProvider 3.44
    */
    static bool isOutsideFloatRange(auto value) {
        switch (value.typeCode()) {
            case NT_NUMBER:
                break;
            case NT_STRING:
                if (!DataProvider::isNumberText(value)) {
                    return False;
                }
                if (DataProvider::isOutsideNumberRange(value)) {
                    return True;
                }
                value = number(trim(value));
                break;
            default:
                return False;
        }
        # NaN and an infinite value minus itself are not zero
        if (value - value != 0n || value == 0n) {
            return False;
        }
        float f = value.toFloat();
        return f == 0.0 || f - f != 0.0;
    }

    #! Returns @ref True if a string with a number that is not zero is zero or infinite as an arbitrary-precision number
    /** @param value a string for which isNumberText() returns @ref True

        @return @ref True for a string such as \c "1e-999999999"

        @since DataProvider 3.44
    */
    static bool isOutsideNumberRange(string value) {
        number n = number(trim(value));
        # NaN and an infinite value minus itself are not zero; the digits before the exponent decide if it is zero
        return n - n != 0n || (n == 0n && value =~ /^[^eE]*[1-9]/);
    }

    #! Returns @ref True if a string is a number with an optional sign, decimal point, and exponent
    /** @param value the string; white space around the number is ignored

        @since DataProvider 3.44
    */
    static bool isNumberText(string value) {
        return value.isEncodingValid()
            && trim(value) =~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?\z/;
    }

    #! Returns the digits of a number that is a 64-bit integer, for a query or a filter that is sent as text
    /** @param value an integer, a float, or an arbitrary-precision number

        @return the digits with an optional sign, or @ref nothing if the value is not a number, has a fraction, or is
        outside the range of an integer

        @par Example:
        @code{.py}
*string text = DataProvider::getIntegerText(5.0);
# text == "5"
text = DataProvider::getIntegerText(5.5);
# text is not set
        @endcode

        @see @ref getNumberText()

        @since DataProvider 3.44
    */
    static *string getIntegerText(auto value) {
        switch (value.typeCode()) {
            case NT_INT:
                return value.toString();
            case NT_FLOAT:
            case NT_NUMBER:
                # a conversion of a value outside the range gives the largest or the smallest integer; the largest
                # one is equal to 2^63 when it is compared as a float
                if (value < 9223372036854775808n && value == value.toInt()) {
                    return value.toInt().toString();
                }
                break;
        }
    }

    #! Returns a number as decimal digits without an exponent, for a query or a filter that is sent as text
    /** @param value an integer, a float, an arbitrary-precision number, or the text of a number, which can have an
        exponent

        @return the digits with an optional sign and decimal point, or @ref nothing if the value is not a number, is
        not finite, or is outside the range of a float.  The text of a float is read back as the same float, and a
        whole float has the digits of its exact value.  The text of a number is that of getExactNumberText().

        @par Example:
        @code{.py}
*string text = DataProvider::getNumberText(123456789.12);
# text == "123456789.12"
text = DataProvider::getNumberText(1.5e10);
# text == "15000000000"
        @endcode

        @see @ref getFloatText()

        @since DataProvider 3.44
    */
    static *string getNumberText(auto value) {
        string text;
        switch (value.typeCode()) {
            case NT_INT:
                return value.toString();
            case NT_FLOAT:
                text = DataProvider::getDecimalFloatText(value);
                break;
            case NT_NUMBER:
                text = DataProvider::getExactNumberText(value);
                break;
            case NT_STRING:
                text = value;
                break;
            default:
                return;
        }
        # NaN and infinity have no digits
        *list<*string> parts = (text =~ x/^([+-]?)([0-9]*)\.?([0-9]*)(?:[eE]([+-]?[0-9]+))?\z/);
        string digits = (parts[1] ?? "") + (parts[2] ?? "");
        if (digits == "") {
            return;
        }
        if (digits !~ /[1-9]/) {
            return "0";
        }
        # outside the range of a float the exponent could give any number of digits
        float f = text.toFloat();
        if (f == 0.0 || f - f != 0.0) {
            return;
        }
        int point = (parts[1] ?? "").size() + (parts[3] ?? "").toInt();
        string whole = "";
        string fraction = "";
        if (point <= 0) {
            fraction = strmul("0", -point) + digits;
        } else if (point >= digits.size()) {
            whole = digits + strmul("0", point - digits.size());
        } else {
            whole = digits.substr(0, point);
            fraction = digits.substr(point);
        }
        whole =~ s/^0+//;
        fraction =~ s/0+$//;
        return (parts[0] == "-" ? "-" : "") + (whole.val() ? whole : "0") + (fraction.val() ? "." + fraction : "");
    }

    #! Parses a DPQL expression string into a DataProviderExpression
    /** @param text the DPQL expression to parse
        @param expressions optional map of expression names to their info for validation

        @return the parsed DataProviderExpression

        @throw DPQL-PARSE-ERROR if the expression contains syntax errors

        @par Example:
        @code{.py}
hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression('@name == "John" && @age > 18');
        @endcode

        @since DataProvider 3.3
    */
    static hash<DataProviderExpression> parseDpqlExpression(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions);
        return parser.parse(text);
    }

    #! Parses a DPQL expression with full diagnostic information
    /** @param text the DPQL expression to parse
        @param expressions optional map of expression names to their info for validation
        @param fields optional map of field names to field definitions for validation

        @return a DpqlParseResult containing the expression, diagnostics, and tokens

        @par Example:
        @code{.py}
hash<DpqlParseResult> result = DataProvider::parseDpqlExpressionWithInfo('@name ==');
if (!result.success) {
    foreach hash<DpqlDiagnostic> diag in (result.diagnostics) {
        printf("Error at %d:%d: %s\n", diag.line, diag.column, diag.message);
    }
}
        @endcode

        @since DataProvider 3.3
    */
    static hash<DpqlParseResult> parseDpqlExpressionWithInfo(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<string, AbstractDataField> fields) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions, fields);
        return parser.parseWithInfo(text);
    }

    #! Serializes a DataProviderExpression to a DPQL string
    /** @param exp the expression to serialize
        @param expressions optional map of expression names to their info

        @return the DPQL string representation of the expression

        @par Example:
        @code{.py}
hash<DataProviderExpression> exp = <DataProviderExpression>{
    "exp": "==",
    "args": (<DataProviderFieldReference>{"field": "name"}, "John"),
};
string dpql = DataProvider::serializeDpqlExpression(exp);
# Result: @name == "John"
        @endcode

        @throw DPQL-SERIALIZE-ERROR an operator that takes two arguments has more in the expression

        @since DataProvider 3.3
    */
    static string serializeDpqlExpression(hash<DataProviderExpression> exp,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlSerializer serializer(expressions ?? DataProviderGenericExpressions);
        return serializer.serialize(exp);
    }

    #! Deserializes an expression from JSON/YAML transport format to typed DataProviderExpression
    /** Converts an untyped hash (as received from JSON/YAML) to a properly typed
        @ref DataProviderExpression with all nested nodes typed.

        @param h the untyped expression hash; must contain an \c exp string key
        @param max_places the number of places that the caller accepts, if lower than @ref DpqlMaxPlaces (see
        @ref dpql_places_lower)

        @return the typed DataProviderExpression

        @throw EXPRESSION-DESERIALIZE-ERROR if \c exp is missing or not a string
        @throw EXPRESSION-ARG-ERROR if an argument hash has an unrecognized format
        @throw EXPRESSION-DESERIALIZE-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51), or more places than allowed (since %DataProvider 3.71)

        @par Example:
        @code{.py}
# From JSON: {"exp": "==", "args": [{"field": "name"}, {"value": "John"}]}
hash<auto> json_exp = {
    "exp": "==",
    "args": ({"field": "name"}, {"value": "John"}),
};
hash<DataProviderExpression> exp = DataProvider::deserializeExpressionFromJson(json_exp);
        @endcode

        @since DataProvider 3.3
        @since %DataProvider 3.71 \a max_places
    */
    static hash<DataProviderExpression> deserializeExpressionFromJson(hash<auto> h, *int max_places) {
        DpqlParser::checkLevels("EXPRESSION-DESERIALIZE-ERROR", h, max_places);
        return DataProvider::deserializeExpressionIntern(h);
    }

    #! Deserializes an expression whose levels have been checked
    private static hash<DataProviderExpression> deserializeExpressionIntern(hash<auto> h) {
        if (!h.hasKey("exp") || h.exp.typeCode() != NT_STRING) {
            throw "EXPRESSION-DESERIALIZE-ERROR", sprintf("expression hash missing \"exp\" string key; got: %y",
                h);
        }
        return <DataProviderExpression>{
            "exp": h.exp,
            "args": h.args
                ? (map DataProvider::deserializeExpressionArgIntern($1), h.args)
                : NOTHING,
        };
    }

    #! Deserializes an expression argument from JSON/YAML transport format
    /** Handles all argument types:
        - Non-hash scalars: returned as-is (plain values)
        - Already-typed hashdecls: passed through (expressions are recursed)
        - \c {"tmpl_context": ..., "tmpl_value": ...}: converted to @ref DataProviderTemplateReference
        - \c {"field": ...} (single key): converted to @ref DataProviderFieldReference
        - \c {"exp": ...}: recursively deserialized via @ref deserializeExpressionFromJson()
        - \c {"value": val}: unwrapped to \c val
        - \c {"start": ..., "end": ...}: converted to @ref DataProviderRangeSpec
        - Unknown hash: throws \c EXPRESSION-ARG-ERROR

        @param arg the argument to deserialize
        @param max_places the number of places that the caller accepts, if lower than @ref DpqlMaxPlaces (see
        @ref dpql_places_lower)

        @return the typed argument

        @throw EXPRESSION-ARG-ERROR if a hash argument has an unrecognized format
        @throw EXPRESSION-DESERIALIZE-ERROR the argument has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51), or more places than allowed (since %DataProvider 3.71)

        @since DataProvider 3.3
        @since %DataProvider 3.71 \a max_places
    */
    static auto deserializeExpressionArgFromJson(auto arg, *int max_places) {
        DpqlParser::checkLevels("EXPRESSION-DESERIALIZE-ERROR", arg, max_places);
        return DataProvider::deserializeExpressionArgIntern(arg);
    }

    #! Deserializes an expression argument whose levels have been checked
    private static auto deserializeExpressionArgIntern(auto arg) {
        if (arg.typeCode() != NT_HASH) {
            # Non-hash scalar or list: return as-is
            return arg;
        }

        # Already-typed hashdecls pass through (recurse into expressions)
        if (arg instanceof hash<DataProviderExpression>) {
            return DataProvider::deserializeExpressionIntern(arg);
        }
        if (arg instanceof hash<DataProviderFieldReference>) {
            return arg;
        }
        if (arg instanceof hash<DataProviderTemplateReference>) {
            return arg;
        }
        if (arg instanceof hash<DataProviderRangeSpec>) {
            return arg;
        }

        # Untyped hash: determine format from keys
        if (arg.hasKey("tmpl_context") && arg.hasKey("tmpl_value")) {
            return <DataProviderTemplateReference>{
                "tmpl_context": arg.tmpl_context,
                "tmpl_value": arg.tmpl_value,
                "raw": arg.raw ?? DpqlSerializer::templateReference(arg.tmpl_context, arg.tmpl_value),
            };
        }
        if (arg.hasKey("field") && arg.size() == 1) {
            return <DataProviderFieldReference>{
                "field": arg.field,
            };
        }
        if (arg.hasKey("exp")) {
            return DataProvider::deserializeExpressionIntern(arg);
        }
        if (arg.hasKey("value")) {
            return arg.value;
        }
        # Range spec: {"start": ..., "end": ...}
        if (arg.size() <= 2 && (arg.hasKey("start") || arg.hasKey("end"))
                && !arg.hasKey("field") && !arg.hasKey("exp") && !arg.hasKey("value")) {
            return <DataProviderRangeSpec>{
                "start": arg.start,
                "end": arg.end,
            };
        }

        throw "EXPRESSION-ARG-ERROR", sprintf("unrecognized expression argument hash format: %y", arg);
    }

    #! Serializes a typed DataProviderExpression to JSON/YAML transport format
    /** Converts a typed expression to an untyped hash suitable for JSON/YAML serialization,
        wrapping plain values in \c {"value": val} to preserve type information.

        @param exp the typed expression to serialize
        @return the untyped hash in transport format

        @throw EXPRESSION-SERIALIZE-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @par Example:
        @code{.py}
hash<DataProviderExpression> exp = <DataProviderExpression>{
    "exp": "==",
    "args": (<DataProviderFieldReference>{"field": "name"}, "John"),
};
hash<auto> json = DataProvider::serializeExpressionToJson(exp);
# Result: {"exp": "==", "args": ({"field": "name"}, {"value": "John"})}
        @endcode

        @since DataProvider 3.3
    */
    static hash<auto> serializeExpressionToJson(hash<DataProviderExpression> exp) {
        DpqlParser::checkLevels("EXPRESSION-SERIALIZE-ERROR", exp);
        return DataProvider::serializeExpressionIntern(exp);
    }

    #! Serializes an expression whose levels have been checked
    private static hash<auto> serializeExpressionIntern(hash<DataProviderExpression> exp) {
        return {
            "exp": exp.exp,
            "args": exp.args
                ? (map DataProvider::serializeExpressionArgIntern($1), exp.args)
                : NOTHING,
        };
    }

    #! Serializes an expression argument to JSON/YAML transport format
    /** Handles all argument types:
        - @ref DataProviderFieldReference "DataProviderFieldReference": \c {"field": name}
        - @ref DataProviderTemplateReference "DataProviderTemplateReference": \c {"tmpl_context": ..., "tmpl_value": ..., "raw": ...}
        - @ref DataProviderRangeSpec "DataProviderRangeSpec": \c {"start": ..., "end": ...}
        - @ref DataProviderExpression "DataProviderExpression": recursively serialized
        - Plain value: wrapped in \c {"value": val}

        @param arg the argument to serialize
        @return the serialized argument

        @throw EXPRESSION-SERIALIZE-ERROR the argument has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.3
    */
    static auto serializeExpressionArgToJson(auto arg) {
        DpqlParser::checkLevels("EXPRESSION-SERIALIZE-ERROR", arg);
        return DataProvider::serializeExpressionArgIntern(arg);
    }

    #! Serializes an expression argument whose levels have been checked
    private static auto serializeExpressionArgIntern(auto arg) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            return {"field": arg.field};
        }
        if (arg instanceof hash<DataProviderTemplateReference>) {
            return {
                "tmpl_context": arg.tmpl_context,
                "tmpl_value": arg.tmpl_value,
                "raw": arg.raw,
            };
        }
        if (arg instanceof hash<DataProviderRangeSpec>) {
            return {
                "start": arg.start,
                "end": arg.end,
            };
        }
        if (arg instanceof hash<DataProviderExpression>) {
            return DataProvider::serializeExpressionIntern(arg);
        }
        return {"value": arg};
    }

    #! Gets all tokens from a DPQL expression for syntax highlighting
    /** @param text the DPQL expression to tokenize
        @param expressions optional map of expression names to their info, which gives the operators that are words:
        a list can follow one (@ref dpql_word_operators); the generic expressions are used if it is not given

        @return a list of tokens with type and position information

        @par Example:
        @code{.py}
list<hash<DpqlTokenInfo>> tokens = DataProvider::getDpqlTokens('@name == "value"');
foreach hash<DpqlTokenInfo> tok in (tokens) {
    printf("Token: %s at %d:%d\n", DpqlTokenTypeNames{tok.type}, tok.line, tok.column);
}
        @endcode

        @since DataProvider 3.3
        @since DataProvider 3.37 added the \a expressions parameter
    */
    static list<hash<DpqlTokenInfo>> getDpqlTokens(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlTokenizer tokenizer(text, DpqlParser::getOperatorWords(expressions ?? DataProviderGenericExpressions));
        return tokenizer.getAllTokens();
    }

    #! Gets DPQL completions at the given cursor position
    /** @param text the DPQL expression text
        @param position cursor position (0-based character offset)
        @param fields available fields for completion
        @param expressions optional map of expression names to their info
        @param template_context optional context hash forwarded to template completion callbacks for filtering

        @return a list of completion items sorted by priority

        @par Example:
        @code{.py}
hash<string, AbstractDataField> fields = {
    "name": new QoreDataField("name", "Name", new QoreStringDataType()),
    "age": new QoreDataField("age", "Age", new QoreIntDataType()),
};
list<hash<DpqlCompletionItem>> items = DataProvider::getDpqlCompletions('@na', 3, fields);
# Returns completions for fields starting with "na"
        @endcode

        @since DataProvider 3.3
    */
    static list<hash<DpqlCompletionItem>> getDpqlCompletions(string text, int position,
            hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<auto> template_context) {
        DpqlCompletionProvider provider(expressions ?? DataProviderGenericExpressions);
        return provider.getCompletions(text, position, fields, template_context);
    }

    #! Returns DPQL completions with search context awareness
    /** When \a server_expressions is provided, completions are filtered to enforce
        search expression rules (field references only with server operators, etc.).

        @param text the DPQL expression text
        @param position cursor position (0-based character offset)
        @param fields available record fields
        @param expressions full expression map (merged base + provider)
        @param template_context optional template context data
        @param server_expressions provider-specific expressions for search context filtering

        @return a list of completion items

        @since DataProvider 3.4
    */
    static list<hash<DpqlCompletionItem>> getDpqlCompletionsWithSearchContext(string text,
            int position, hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<auto> template_context,
            *hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        DpqlCompletionProvider provider(expressions ?? DataProviderGenericExpressions);
        return provider.getCompletionsWithContext(<DpqlCompletionContext>{
            "text": text,
            "position": position,
            "fields": fields,
            "expressions": expressions ?? DataProviderGenericExpressions,
            "template_context": template_context,
            "server_expressions": server_expressions,
        });
    }

    #! Returns signature help for the DPQL function call at the given position
    /** @param text the DPQL expression text
        @param position cursor position (0-based character offset)
        @param expressions optional expression map; defaults to @ref DataProviderGenericExpressions

        @return signature help info, or @ref nothing if the cursor is not inside a function call

        @since DataProvider 3.4
    */
    static *hash<DpqlSignatureHelp> getDpqlSignatureHelp(string text, int position,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlCompletionProvider provider(expressions ?? DataProviderGenericExpressions);
        return provider.getSignatureHelp(text, position);
    }

    #! Sets callbacks for template reference resolution
    /** Delegates to @ref AbstractDataProvider::setTemplateCallbacks()

        @see AbstractDataProvider::setTemplateCallbacks() for full documentation

        @since DataProvider 3.3
    */
    static bool setTemplateCallbacks(
            code<auto(string, string, *hash<auto>)> expand,
            *code<*AbstractDataProviderType(string, string, *hash<auto>)> resolve_type,
            *code<auto(*hash<auto>)> list_contexts,
            *code<auto(string, string, *hash<auto>)> list_values) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("set the template callbacks",
            (expand, resolve_type, list_contexts, list_values));
        return AbstractDataProvider::setTemplateCallbacks(expand, resolve_type, list_contexts, list_values);
    }

    #! Clears all template callbacks and resets the lock
    /** Delegates to @ref AbstractDataProvider::clearTemplateCallbacks()

        @see AbstractDataProvider::clearTemplateCallbacks() for full documentation

        @since DataProvider 3.3
    */
    static clearTemplateCallbacks() [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("clear the template callbacks", NOTHING);
        AbstractDataProvider::clearTemplateCallbacks();
    }

    #! Returns registered DPQL template contexts
    /** @param template_context optional application context passed to the registered callback

        @return registered template contexts, if a context callback is configured

        Delegates to @ref AbstractDataProvider::getTemplateContexts().

        @since DataProvider 3.5
    */
    static *list<hash<auto>> getTemplateContexts(*hash<auto> template_context) {
        return AbstractDataProvider::getTemplateContexts(template_context);
    }

    #! Returns registered DPQL template values for a context
    /** @param ctx the template context name
        @param prefix optional value prefix used to restrict completion results
        @param template_context optional application context passed to the registered callback

        @return registered template values for the requested context, if a value callback is configured

        Delegates to @ref AbstractDataProvider::getTemplateValues().

        @since DataProvider 3.5
    */
    static *list<hash<auto>> getTemplateValues(string ctx, string prefix, *hash<auto> template_context) {
        return AbstractDataProvider::getTemplateValues(ctx, prefix, template_context);
    }

    #! Resolves the type of a DPQL template reference
    /** @param ctx the template context name
        @param value the template value name
        @param template_context optional application context passed to the registered callback

        @return the resolved type, if a type callback is configured and resolves the reference

        Delegates to @ref AbstractDataProvider::resolveTemplateType().

        @since DataProvider 3.5
    */
    static *AbstractDataProviderType resolveTemplateType(string ctx, string value,
            *hash<auto> template_context) {
        return AbstractDataProvider::resolveTemplateType(ctx, value, template_context);
    }

    #! Validates a DPQL expression against available fields
    /** @param text the DPQL expression to validate
        @param fields available fields
        @param expressions optional map of expression names to their info
        @param server_expressions optional map of server-side expression names to their info for search
        expression validation

        @return a list of diagnostic messages for any validation errors

        @par Example:
        @code{.py}
list<hash<DpqlDiagnostic>> errors = DataProvider::validateDpqlExpression(
    '@unknown_field == "value"',
    my_fields
);
if (errors) {
    foreach hash<DpqlDiagnostic> err in (errors) {
        printf("Error: %s\n", err.message);
    }
}
        @endcode

        @since DataProvider 3.3
    */
    static list<hash<DpqlDiagnostic>> validateDpqlExpression(string text,
            hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions, fields);
        hash<DpqlParseResult> result = parser.parseWithInfo(text);
        list<hash<DpqlDiagnostic>> diags = result.diagnostics;
        if (result.success && result.expression) {
            diags += parser.validate(result.expression, fields);
            # Search expression validation — only when server_expressions is provided
            if (server_expressions) {
                diags += parser.validateSearchExpression(result.expression, server_expressions);
            }
        }
        return diags;
    }

    #! Parses a single-provider DPQL query string into a typed @ref DataProviderQuery
    /** @param text the DPQL query string to parse
        @param expressions optional map of expression names to their info for validation

        @return the parsed @ref DataProviderQuery

        @throw DPQL-PARSE-ERROR if the query has syntax or structural errors

        @since %DataProvider 3.80
    */
    static hash<DataProviderQuery> parseDpqlQuery(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions);
        return parser.parseQuery(text);
    }

    #! Parses a single-provider DPQL query string with full diagnostic and token information
    /** @param text the DPQL query string to parse
        @param expressions optional map of expression names to their info for validation
        @param fields optional map of field names to field definitions for type-hint context

        @return a @ref DpqlQueryParseResult containing the query, positioned diagnostics, and tokens

        @since %DataProvider 3.80
    */
    static hash<DpqlQueryParseResult> parseDpqlQueryWithInfo(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<string, AbstractDataField> fields) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions, fields);
        return parser.parseQueryWithInfo(text);
    }

    #! Serializes a @ref DataProviderQuery to canonical DPQL query text
    /** @param query the typed query to serialize
        @param expressions optional map of expression names to their info

        @return the canonical DPQL query text

        @throw DPQL-SERIALIZE-ERROR if the query has an invalid shape or unsupported joins

        @since %DataProvider 3.80
    */
    static string serializeDpqlQuery(hash<DataProviderQuery> query,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlSerializer serializer(expressions ?? DataProviderGenericExpressions);
        return serializer.serializeQuery(query);
    }

    #! Validates a DPQL query string against optional source record fields and server expressions
    /** @param text the DPQL query string to validate
        @param fields optional map of available source fields for path and type validation
        @param expressions optional map of expression names to their info
        @param server_expressions optional map of server-side expression names for \c where validation

        @return a list of positioned diagnostic messages for any syntax, structural, or field validation errors

        @since %DataProvider 3.80
    */
    static list<hash<DpqlDiagnostic>> validateDpqlQuery(string text,
            *hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions, fields);
        hash<DpqlQueryParseResult> result = parser.parseQueryWithInfo(text);
        list<hash<DpqlDiagnostic>> diags = result.diagnostics;
        if (result.success && exists result.query) {
            diags += parser.validateQuery(result.query, fields, server_expressions);
        }
        return diags;
    }

    #! Gets all tokens from a DPQL query for syntax highlighting
    /** @param text the DPQL query text
        @param expressions optional map of expression names to their info

        @return a list of tokens with type and position information

        @since %DataProvider 3.80
    */
    static list<hash<DpqlTokenInfo>> getDpqlQueryTokens(string text,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlParser parser(expressions ?? DataProviderGenericExpressions);
        return parser.parseQueryWithInfo(text).tokens;
    }

    #! Gets DPQL query completions at the given cursor position
    /** @param text the DPQL query text
        @param position cursor position (0-based character offset)
        @param fields available source fields for completion
        @param expressions optional map of expression names to their info
        @param template_context optional context hash forwarded to template completion callbacks

        @return a list of completion items sorted by priority

        @since %DataProvider 3.80
    */
    static list<hash<DpqlCompletionItem>> getDpqlQueryCompletions(string text, int position,
            hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<auto> template_context) {
        DpqlCompletionProvider provider(expressions ?? DataProviderGenericExpressions);
        return provider.getQueryCompletions(text, position, fields, template_context);
    }

    #! Gets signature help for a DPQL query at the given cursor position
    /** @param text the DPQL query text
        @param position cursor position (0-based character offset)
        @param expressions optional map of expression names to their info

        @return signature help information, or @ref nothing if the cursor is not inside a function or aggregate call

        @since %DataProvider 3.80
    */
    static *hash<DpqlSignatureHelp> getDpqlQuerySignatureHelp(string text, int position,
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        DpqlCompletionProvider provider(expressions ?? DataProviderGenericExpressions);
        return provider.getQuerySignatureHelp(text, position);
    }

    #! Loads data providers from the environment
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox
    */
    static loadProvidersFromEnvironment(*LoggerInterface logger) {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot load data providers from the environment; bulk environment module loading "
                "is restricted to trusted host code";
        }
        DataProvider::loadFromEnvironment("get_data_provider_map", "data provider", NOTHING, logger);
    }

    #! Loads data providers from the environment and returns every structured loading failure
    /** Unlike @ref loadProvidersFromEnvironment(), failures are returned to the caller instead of being written to
        standard error. Failed modules are not recorded as loaded, so a later call can retry them and cannot silently
        certify a partial discovery result.

        @param logger optional logger for successful loading activity

        @return every module loading failure in environment declaration order; an empty list means that all declared
            modules loaded successfully

        For code restricted from external information (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO", see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), the
        modules of the \c QORE_DATA_PROVIDERS environment variable are loaded as for other code, but the failures
        name no module of the environment: \c module is \c "QORE_DATA_PROVIDERS[<n>]" (the position of the module in
        the variable, or \c "QORE_DATA_PROVIDERS (nested)" for a provider module that such a module names), \c description is a generic text and \c argument is not set, as the module names, their paths
        and the texts of their errors are information about the host (see @ref sandbox_ambient_host_data)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox, as for
        @ref loadProvidersFromEnvironment() (qore#9062)

        @since DataProvider 3.8
    */
    static list<hash<DataProviderEnvironmentLoadFailureInfo>> loadProvidersFromEnvironmentWithReport(
            *LoggerInterface logger) {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot load data providers from the environment; bulk environment module loading "
                "is restricted to trusted host code";
        }
        list<hash<DataProviderEnvironmentLoadFailureInfo>> failures
            = new list<hash<DataProviderEnvironmentLoadFailureInfo>>();
        DataProvider::loadFromEnvironment("get_data_provider_map", "data provider", NOTHING, logger,
            sub (hash<DataProviderEnvironmentLoadFailureInfo> failure) {
                failures += failure;
            });
        # the names of the environment's modules only for a caller that could read the environment itself
        # (qore#7586)
        if (failures && !SandboxManager::callerMayReadExternalInfo()) {
            list<string> mods = DataProvider::envModuleList(DataProvider::envModulesLive());
            list<hash<DataProviderEnvironmentLoadFailureInfo>> hidden
                = new list<hash<DataProviderEnvironmentLoadFailureInfo>>();
            foreach hash<DataProviderEnvironmentLoadFailureInfo> failure in (failures) {
                int pos = -1;
                foreach string mod in (mods) {
                    if (mod == failure.module) {
                        pos = $#;
                        break;
                    }
                }
                hidden += <DataProviderEnvironmentLoadFailureInfo>{
                    "phase": failure.phase,
                    # a module that a module of the environment names has no position in it
                    "module": pos >= 0 ? sprintf("QORE_DATA_PROVIDERS[%d]", pos) : "QORE_DATA_PROVIDERS (nested)",
                    "error": failure.error,
                    "description": "a data provider module of the environment could not be loaded",
                };
            }
            failures = hidden;
        }
        return failures;
    }

    #! Tries to load a data provider from the environment from the connection name
    /** Each module of the \c QORE_DATA_PROVIDERS environment variable is loaded, and the name is looked up as a
        connection (with \c get_connection()) and then, if that raises \c CONNECTION-ERROR, as a datasource connection
        (with \c get_ds_string_ex(), whose snapshot creates the datasource of a provider module that the host
        configured, as the host's choice: see the DatasourceProvider module), on every call in which a module is
        loaded or one was loaded before: after each
        module, and after each provider module of its \c get_data_provider_map() that is loaded; a module whose
        registration has completed (all of the provider modules of its map are loaded, or it has no map) is not loaded
        again

        @param name the name of the connection
        @param subtype the subtype of the data provider of the connection, if any
        @param logger the logger to set on the connection, if any

        @return the data provider of the connection, or @ref nothing if getting the connection or its data provider
        raises \c CONNECTION-ERROR (ex: no connection of the name exists) and creating the data provider of a
        datasource connection of the name raises \c NO-FUNCTION, \c DATASOURCE-ERROR (ex: no datasource connection of
        the name exists) or \c DATASOURCE-PARSE-ERROR, or if none of the modules of \c QORE_DATA_PROVIDERS can be
        loaded (the name is then not looked up).  If \c QORE_DATA_PROVIDERS is not set, the name is looked up once, as
        the connections come from the modules of \c QORE_CONNECTION_PROVIDERS and \c QORE_DATASOURCE_PROVIDERS

        @throw any exception raised by getting the connection or its data provider (ex: an exception of the data
        provider of the connection) other than \c CONNECTION-ERROR, or by creating the data provider of a datasource
        connection other than \c NO-FUNCTION, \c DATASOURCE-ERROR and \c DATASOURCE-PARSE-ERROR, also from the lookup
        made after a \c QORE_DATA_PROVIDERS module is loaded (it was reported as an invalid module before %Qore 3.0;
        qore#7484)

        @note the connection or datasource is resolved with the ConnectionProvider and DatasourceProvider modules, so
        code that may not receive the host's secrets
        (@ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")
        gets a data provider only for a connection or datasource of a provider module that declares that it resolves
        names for the calling code (see the documentation of the provider modules in the ConnectionProvider and
        DatasourceProvider modules); for any other name, @ref nothing is returned as for an unknown name

        @note For code that a sandbox governs, no module of \c QORE_DATA_PROVIDERS is loaded: if the variable is set,
        the name is looked up once with the modules that are loaded already (qore#9062)
    */
    static *AbstractDataProvider tryLoadProviderForConnectionFromEnv(string name, *string subtype,
            *LoggerInterface logger) {
        load_module("ConnectionProvider");
        load_module("DatasourceProvider");
        hash<SymbolInfo> info = <SymbolInfo>{
            "type": "connection",
            "name": name,
            "subtype": subtype,
        };
        *object v;
        bool env_modules = DataProvider::envModuleList(DataProvider::envModulesLive()).val();
        if (SandboxManager::isSandboxed()) {
            # sandboxed code loads no module of the environment (qore#9062)
            if (env_modules) {
                v = DataProvider::checkSymbol(info, logger);
            }
        } else if (!env_modules) {
            # connections do not come from data provider modules: no module has to be loaded to look the name up
            v = DataProvider::checkSymbol(info, logger);
        } else {
            v = DataProvider::loadFromEnvironment("get_data_provider_map", "data provider", info, logger);
        }
        if (v) {
            return cast<AbstractDataProvider>(v);
        }
    }

    #! Registers all known data provider types
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox
    */
    static registerKnownTypes() [dom=PROCESS_CONTROL] {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot register known data provider types; bulk type module loading is "
                "restricted to trusted host code";
        }
        # register basic qore types
        DataProvider::registerType("qore/hash", new HashDataType());
        DataProvider::registerType("qore/string", new QoreStringDataType());
        DataProvider::registerType("qore/int", new QoreIntDataType());
        DataProvider::registerType("qore/number", new QoreNumberDataType());
        DataProvider::registerType("qore/float", new QoreFloatDataType());
        DataProvider::registerType("qore/date", new QoreDateDataType());
        DataProvider::registerType("qore/bool", new QoreBoolDataType());
        DataProvider::registerType("qore/binary", new QoreBinaryDataType());

        # the basic qore types are built-in types visible to tenant-isolated code; mark each explicitly.  No type is
        # marked by the mark of a type above it, so every type-registering module is responsible for marking its own
        # types.  The @ref TypeMap modules are loaded next; the bare @ref TypeMap keys ("qore/ftp" etc.) are routing
        # prefixes, not registered types.  Of those modules, FtpPollerUtil marks the type it registers
        # ("qore/ftp/event") built-in in its own init code; SftpPollerUtil (in the external module-ssh2) and
        # FsEventPollerUtil do not yet mark theirs, so their types remain host-only and are not visible to
        # tenant-isolated code until those two modules are updated to mark them (follow-up) (qore#10127)
        map type_cache.markBuiltin($1), (
            "qore/hash", "qore/string", "qore/int", "qore/number", "qore/float", "qore/date", "qore/bool",
            "qore/binary",
        );

        map DataProvider::tryLoad($1, True), TypeMap.iterator();
    }

    #! Loads data types from the environment
    /** @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is governed by a sandbox
    */
    static loadTypesFromEnvironment(*LoggerInterface logger) {
        if (SandboxManager::isSandboxed()) {
            throw "DATA-PROVIDER-REGISTRATION-DENIED",
                "sandboxed code cannot load data provider types from the environment; bulk environment module "
                "loading is restricted to trusted host code";
        }
        DataProvider::loadFromEnvironment("get_type_provider_map", "type", NOTHING, logger);
    }

    #! Converts an info hash with objects to a hash with string descriptions instead of the objects
    /** @param info0 the raw info with objects describing the types
        @param with_type_info if @ref True then more type information will be returned in the response

        With \a with_type_info, each type is described completely, as
        @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()" gives it, except a
        type that needs too many type descriptions: it has a shortened description, with
        @ref DataProvider::DataTypeInfo::shortened "shortened" set, and the other types are described all the same.
        getInfo() for that type alone raises \c DATA-TYPE-INFO-ERROR if the type needs more than getInfo() can make.

        At most 20000 type descriptions are made for one answer, also counting those made for a type whose description
        is then shortened, and one more for each type.  A type can have half of those that are left, so large types
        can be shortened, and which ones depends on their size and order.  A type that refers to no other type is
        always complete.
    */
    static hash<auto> getInfoAsData(hash<auto> info0, *bool with_type_info) {
        # the number of type descriptions that can still be made for this answer
        int left = Priv::MaxAnswerTypes;
        # strip types
        hash info = info0;
        foreach hash<auto> i0 in (info.pairIterator()) {
            if (i0.value.typeCode() == NT_HASH) {
                if (i0.key =~ /_options/ || i0.key == "events" || i0.key == "messages") {
                    # if the info key value is a hash with a "type" key, then return the type name instead of the type
                    # object
                    map info{i0.key}{$1.key}.type = (map $1.getName(), $1.value.type),
                        i0.value.pairIterator(),
                        $1.value.type;
                    if (with_type_info) {
                        foreach hash<auto> i1 in (i0.value.pairIterator()) {
                            if (i1.value.type) {
                                info{i0.key}{i1.key}.type_info
                                    = DataProvider::getAnswerTypeInfo(i1.value.type, \left);
                            }
                        }
                    }
                } else if (i0.key == "expressions") {
                    foreach hash<auto> i1 in (i0.value.pairIterator()) {
                        info{i0.key}{i1.key}.args = map (
                            "type_code": SignatureTypeCodeMap{$1.type_code},
                            "type": $1.type.getName(),
                        ), i1.value.args;
                        info{i0.key}{i1.key}.return_type = i1.value.return_type.getName();
                        if (with_type_info) {
                            *list<hash<auto>> arg_info;
                            if (exists i1.value.args) {
                                arg_info = ();
                                foreach hash<auto> arg in (i1.value.args) {
                                    push arg_info, {
                                        "type_code": SignatureTypeCodeMap{arg.type_code},
                                        "type": Priv::get_answer_type_info(arg.type, \left),
                                    };
                                }
                            }
                            info{i0.key}{i1.key}.arg_type_info = arg_info;
                            info{i0.key}{i1.key}.return_type_info
                                = Priv::get_answer_type_info(i1.value.return_type, \left);
                        }
                    }
                }
            }
        }
        return info;
    }

    #! Returns the description of the type of an option, event or message, or a list for a list of types
    /** @param types the type or a list of types
        @param left the number of type descriptions that can still be made for the answer
    */
    private:internal static auto getAnswerTypeInfo(auto types, reference<int> left) {
        if (types.typeCode() != NT_LIST) {
            return Priv::get_answer_type_info(types, \left);
        }
        list<hash<DataTypeInfo>> rv = ();
        foreach AbstractDataProviderType type in (types) {
            push rv, Priv::get_answer_type_info(type, \left);
        }
        return rv;
    }

    #! Returns data provider info with its types described by plain data
    /** The types of options, expressions, events, and messages are replaced by their descriptions, as in actions
        from the data provider index, so the info can be serialized and restored with @ref restoreIndexedInfo()
        in a process that has not loaded the modules that define the types

        By default each description is complete, as
        @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()" gives it: a type
        is described again at every place that refers to it, so the descriptions of types that refer to each other can
        be very large.  With \a tables, each type with fields and each union type is described once in the type table
        of a description (@ref DataProvider::DataTypeInfo::type_graph "type_graph"), and the description refers to it
        by its key (@ref DataProvider::DataTypeInfo::type_ref "type_ref"), as in the option types of actions from the
        data provider index.

        @param info the data provider info with type objects
        @param tables if @ref True, the types are described with type tables; code that reads such descriptions must
        restore them with restoreIndexedInfo(), or with
        @ref DataProvider::AbstractDataProviderType::get(hash<DataTypeInfo>) "AbstractDataProviderType::get()" for one
        type, as a description that is a reference does not give the type's fields itself

        @return the info with type descriptions

        @par Example:
        @code{.py}
%requires json
hash<IndexedDataProviderInfo> indexed = DataProvider::getIndexedInfo(provider.getInfo());
string json = make_json(indexed);
        @endcode

        @throw DATA-TYPE-GRAPH-ERROR \a tables is @ref True and a type graph is already being described in this thread

        @since %DataProvider 3.8
        @since %DataProvider 3.60 added the \a tables argument
    */
    static hash<IndexedDataProviderInfo> getIndexedInfo(hash<DataProviderInfo> info, *bool tables) {
        # one builder for all types, so that a type that several types refer to is described once
        *DataTypeGraphBuilder builder = tables ? new DataTypeGraphBuilder() : NOTHING;
        hash<auto> rv = getBaseInfo(info);
        foreach string key in (DataProviderInfoOptionMembers) {
            rv{key} = exists info{key} ? (map {
                $1.key: cast<hash<IndexedDataProviderOptionInfo>>(getMembersExcept($1.value, "type") + {
                    "type_info": (map DataProvider::describeType($1, builder), $1.value.type),
                }),
            }, info{key}.pairIterator()) : NOTHING;
        }
        rv.expressions = exists info.expressions ? (map {
            $1.key: cast<hash<IndexedDataProviderExpressionInfo>>(
                getMembersExcept($1.value, ("args", "return_type")) + {
                "args": (map <IndexedDataProviderSignatureTypeInfo>{
                    "type_info": DataProvider::describeType($1.type, builder),
                    "type_code": $1.type_code,
                }, $1.value.args),
                "return_type_info": DataProvider::describeType($1.value.return_type, builder),
            }),
        }, info.expressions.pairIterator()) : NOTHING;
        foreach string key in ("events", "messages") {
            rv{key} = exists info{key} ? (map {
                $1.key: <IndexedDataProviderMessageInfo>{
                    "desc": $1.value.desc,
                    "type_info": DataProvider::describeType($1.value.type, builder),
                },
            }, info{key}.pairIterator()) : NOTHING;
        }
        return cast<hash<IndexedDataProviderInfo>>(rv);
    }

    #! Returns the complete description of a type, or with a builder the description with its type table
    private:internal static hash<DataTypeInfo> describeType(AbstractDataProviderType type,
            *DataTypeGraphBuilder builder) {
        return builder ? builder.getDescription(builder.add(type)) : type.getInfo();
    }

    #! Returns data provider info with type objects from info with its types described by plain data
    /** Each type is created from its description with
        @ref AbstractDataProviderType::get(hash<DataTypeInfo>) "AbstractDataProviderType::get()"; it has the
        described structure and constraints but not any custom behavior of the original type's class.  No provider
        module is loaded.

        @param info the data provider info with type descriptions, as in an action from the data provider index

        @return the info with type objects

        @par Example:
        @code{.py}
*hash<auto> action = ProviderIndexUtil::tryGetActionMetadata("OpenSearch", "search-index");
if (action.data_provider_info) {
    hash<DataProviderInfo> info = DataProvider::restoreIndexedInfo(action.data_provider_info);
}
        @endcode

        @throw TYPE-ARG-ERROR a type description has only a type path, and the path is not registered in this
        process
        @throw TYPE-ERROR a type description names a base type that cannot be restored

        @since %DataProvider 3.8
    */
    static hash<DataProviderInfo> restoreIndexedInfo(hash<IndexedDataProviderInfo> info) {
        hash<auto> rv = getBaseInfo(info);
        foreach string key in (DataProviderInfoOptionMembers) {
            rv{key} = exists info{key} ? (map {
                $1.key: cast<hash<DataProviderOptionInfo>>(getMembersExcept($1.value, "type_info") + {
                    "type": (map Priv::get_data_type($1), $1.value.type_info),
                }),
            }, info{key}.pairIterator()) : NOTHING;
        }
        rv.expressions = exists info.expressions ? (map {
            $1.key: cast<hash<DataProviderExpressionInfo>>(
                getMembersExcept($1.value, ("args", "return_type_info")) + {
                "args": (map <DataProviderSignatureTypeInfo>{
                    "type": Priv::get_data_type($1.type_info),
                    "type_code": $1.type_code,
                }, $1.value.args),
                "return_type": Priv::get_data_type($1.value.return_type_info),
            }),
        }, info.expressions.pairIterator()) : NOTHING;
        foreach string key in ("events", "messages") {
            rv{key} = exists info{key} ? (map {
                $1.key: <DataProviderMessageInfo>{
                    "desc": $1.value.desc,
                    "type": Priv::get_data_type($1.value.type_info),
                },
            }, info{key}.pairIterator()) : NOTHING;
        }
        return cast<hash<DataProviderInfo>>(rv);
    }

    #! Returns the members of data provider info that do not hold types
    private static hash<auto> getBaseInfo(hash<DataProviderBaseInfo> info) {
        return getMembersExcept(info, DataProviderInfoOptionMembers + ("expressions", "events", "messages"));
    }

    #! Returns a typed hash's members, except the given ones, as an untyped hash
    private static hash<auto> getMembersExcept(hash<auto> h, softlist<string> except) {
        hash<string, bool> skip = map {$1: True}, except;
        return map {$1.key: $1.value}, h.pairIterator(), !skip{$1.key};
    }

    #! Sets the flag that allows for automatic configuration from environment variables
    /** Must be called before any requests for types or factories are made, or an exception is raised

        @throw DATA-PROVIDER-ERROR cannot call this method after requests for types or factories are made
    */
    static setAutoConfig() [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("allow automatic configuration", NOTHING);
        if (env_config_locked) {
            throw "DATA-PROVIDER-ERROR", "cannot call DataProvider::setAutoConfigFromEnvironment() after type or "
                "factories have been loaded";
        }
        allow_env_config = True;
    }

    #! Returns the auto config flag for the calling code
    /** @return @ref True if setAutoConfig() was called and the calling code may receive the host's secrets (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()"):
        data providers take missing options (including client secrets and passwords) from the environment only then,
        so code restricted from external information and sandboxed code give their own options, unless the host
        grants them with a policy barrier or a system-policy capability (qore#6844)
    */
    static bool getAutoConfig() {
        return allow_env_config && SandboxManager::callerMayReceiveHostSecrets();
    }

    #! Returns a list of strings in a path separated by "/" characters
    static list<string> getPathList(string path) {
        return DataProvider::getPathList(\path);
    }

    #! Returns a list of strings in a path separated by "/" characters, normalizes the argument
    static list<string> getPathList(reference<string> path) {
        # remove leading "/" chars
        path =~ s/^\/+//;
        # combine multiple "/" chars into a single char
        path =~ s/\/+/\//g;
        list<string> rv = path.split("/");
        path = "/" + path;
        return rv;
    }

    #! Registers a static initializer
    /** Called by restricted code that a sandbox governs, or code that acts for it, or by code that a sandbox governs with an
        initializer that records the provenance of a sandbox or runs the code of a sandboxed Program, \a init runs at
        once, on the calling thread: no code registered under a sandbox runs later on another thread (qore#7745).

        Called by code that only parse options restrict (no sandbox), also the initialization of a module that such
        code loads first by its path, \a init is deferred as for any code that no sandbox governs: only a sandbox needs
        protection (qore#8245).  Code that no sandbox governs cannot register an initializer that cannot be checked.

        An initializer must not wait for another thread in a way the catalog's cycle checks do not see (such as a
        @ref Qore::Thread::Queue "Queue" or @ref Qore::Thread::Counter "Counter") if that thread reads the catalog,
        because that thread waits for the active static-initializer run (see @ref checkStaticInit()).

        @throw DATA-PROVIDER-REGISTRATION-DENIED code that no sandbox governs and that has no restrictions registers
        an initializer that cannot be checked (see
        Qore::SandboxManager::checkUnrestrictedOrigin(); since %DataProvider 3.14)

        @since DataProvider 3.0
    */
    static registerStaticInitializer(code init) [dom=PROCESS_CONTROL] {
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(init)) {
            init();
            return;
        }
        # an initializer that runs later, for another caller, records no restrictions (qore#8245)
        if (!SandboxManager::isSandboxed()) {
            DataProviderSandboxState::checkTrustedInitialization("static initializer", "", init);
        }
        # the initializer that is kept is checked and marked: it runs for the first caller that reads the catalog,
        # and code that a sandbox governs that the host lends an object that it captured cannot change it unchecked
        # (qore#6948)
        if (DataProviderSandboxState::marksSharedValue(init)) {
            DataProviderSandboxState::markSharedValue("DATA-PROVIDER-REGISTRATION-DENIED",
                "register a static initializer of the data provider catalog", init);
        }
        ilist += init;
    }

    #! Checks for static initialization
    /** Runs the static initializers registered with registerStaticInitializer() that have not run yet.  They are the
        code of the modules that registered them, which create state that every later caller uses: a caller that a
        sandbox governs, also a trusted (governed) one, or that may not change a process-wide registry
        (DataProviderSandboxState::mayRegisterShared(), which fails closed) does not run them on its own thread, where
        what they create would record its sandbox; the catalog worker, which no sandbox governs, runs them while it
        waits (see DataProviderActionCatalog::runStaticInitOnWorker()).  Such a caller on a thread that runs the
        initializers already leaves those registered meanwhile for the next check.

        In a publisher that DataProviderActionCatalog::publishQualifiedDiscovery() runs with the lock of the catalog,
        the call does not wait for another thread that runs the initializers, which can need that lock: it returns
        while that thread still runs them.

        A caller that finds the pending list empty while another thread's run is still in progress waits for that run
        to finish on its own thread (including when it holds an application lock or reads a @ref LazySharedValue
        outside the catalog), unless it is excluded from waiting (the runner itself, a thread loading a module, a
        thread holding the catalog or a schema lock, a catalog worker, a thread initializing an app or reading a
        catalog lazy value, or a wait that would close a cycle).  A host thread loading a module that finds the
        pending list non-empty while another thread holds the lock only tries to take the lock and returns without
        waiting, with the initializers possibly unfinished, so a runner that needs the module being loaded does not
        deadlock.  An initializer must not wait for another thread in a way the catalog's cycle checks do not see
        (such as a @ref Qore::Thread::Queue "Queue" or @ref Qore::Thread::Counter "Counter") if that thread reads the
        catalog, as that thread waits for the active run.

        In the child of a \c fork() that another thread than the one that runs the initializers made, the initializers
        that had not begun run with the first check of the child, before those registered later.  The initializer that
        was running at the \c fork() is not run again: what it had done until then is in the child too, and the rest is
        missing there.  A process that forks while modules are being loaded should therefore call this method before
        it forks.

        Known limits in the child of a \c fork(): if another thread in the parent held \c init_lck (see
        @ref DataProviderActionCatalog::checkFork()) at the time of \c fork(), that lock remains held by a thread that
        no longer exists in the child; and if the thread running the initializers itself forks, its active run keeps
        the parent's fork generation so other threads of the child do not wait for it.

        @throw DATA-PROVIDER-LAZY-INIT-ERROR a caller that may not run the initializers is loading a module, or has no
        catalog worker to run them
        @throw DATA-PROVIDER-LAZY-WORKER-STOPPED the catalog worker ended before it ran the initializers

        @since DataProvider 3.0
    */
    static checkStaticInit() {
        # first: what the thread that runs the initializers has taken from the list is put back
        if (static_init_fork_gen != get_fork_generation()) {
            DataProvider::checkStaticInitFork();
        }
        while (True) {
            int seq = Priv::StaticInitRun::seq;
            *hash<auto> run = Priv::StaticInitRun::run;
            if (run && run.fork_gen == get_fork_generation()) {
                if (!DataProviderActionCatalog::waitStaticInitRun(run)) {
                    # excluded from waiting (runner itself, module loader, lock holder, worker, etc.): still run or
                    # trylock if ilist is non-empty (e.g. nested run on the runner)
                    if (ilist) {
                        string tkey = gettid().toString();
                        on_exit remove Priv::StaticInitRun::waits{tkey};
                        bool no_wait = False;
                        if (!DataProviderActionCatalog::runStaticInitOnWorker(\no_wait)) {
                            DataProvider::checkStaticInitIntern(no_wait);
                        }
                    }
                    return;
                }
                continue;
            }
            if (ilist) {
                # set before the wait is recorded; if this thread runs the initializers already, its record is gone
                string tkey = gettid().toString();
                on_exit remove Priv::StaticInitRun::waits{tkey};
                # the initializers do not run on the thread of a caller that a sandbox governs (qore#8831)
                bool no_wait = False;
                if (!DataProviderActionCatalog::runStaticInitOnWorker(\no_wait)) {
                    DataProvider::checkStaticInitIntern(no_wait);
                }
                return;
            }
            # re-check Priv::StaticInitRun::run, ilist, and the run sequence after seeing ilist empty: a run may have
            # started (or failed and been replaced by another run) between the reads above (qore#10061)
            run = Priv::StaticInitRun::run;
            if ((!run || run.fork_gen != get_fork_generation()) && !ilist && Priv::StaticInitRun::seq == seq) {
                return;
            }
        }
    }

    #! Defers static initialization until restoreStaticInitialization() is called
    /** @since DataProvider 3.0
    */
    static deferStaticInitialization() [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("defer static initialization", NOTHING);
        push ilist_save, extract ilist, 0;
    }

    #! Restores static initialization deferred by deferStaticInitialization()
    /** @since DataProvider 3.0
    */
    static restoreStaticInitialization() [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code
        DataProvider::checkNotRestricted("restore static initialization", NOTHING);
        if (*list<code> l = pop ilist_save) {
            ilist += l;
        }
    }

    #! Recovers the state of the static initializers in the child of a fork()
    /** If a thread that the child does not have was running them, the initializers that had not begun are put back
        ahead of those registered since, in their order, and the lock that this thread held is replaced, as nothing can
        release it.  The initializer that was running is not run again.  If the thread that runs them made the fork(),
        it goes on in the child, with its lock
    */
    private static checkStaticInitFork() {
        bool lost = False;
        # the thread that runs the initializers has their lock in the child too
        if (!Priv::_static_init_running) {
            Mutex l = static_init_lock;
            # the lock tells if its owner exists: LOCK-ERROR is raised at once if not; if another thread of the child
            # has it, the wait ends after its time, as this thread can hold the lock of the catalog, which that one
            # needs
            defer_thread_cancel(sub () {
                try {
                    if (!l.lock(1ms)) {
                        l.unlock();
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "LOCK-ERROR") {
                        rethrow;
                    }
                    lost = True;
                }
            });
        }
        AutoLock al(static_init_fork_lock);
        int fork_gen = get_fork_generation();
        if (static_init_fork_gen == fork_gen) {
            return;
        }
        if (lost) {
            # in the order of the lost thread: a nested run ends before the run around it goes on.  The lock is replaced
            # last: if this ends early, the next check finds the lost owner again and goes on
            while (Priv::StaticInitRun::taken) {
                splice ilist, 0, 0, (shift Priv::StaticInitRun::taken);
            }
            remove Priv::StaticInitRun::run;
            remove Priv::StaticInitRun::tid;
            ++Priv::StaticInitRun::seq;
            static_init_lock = new Mutex();
        }
        static_init_fork_gen = fork_gen;
    }

    #! Runs the static initializers with their lock held
    /** @param no_wait @ref True for a thread that holds the lock of the catalog, which the thread that runs the
        initializers can need: if another thread runs them, they are left to that thread
    */
    private static checkStaticInitIntern(bool no_wait) {
        # an initializer, or a publisher that it calls, checks again on the thread that runs the initializers
        if (static_init_lock.lockOwner()) {
            DataProvider::runStaticInit();
            return;
        }
        # before the lock is taken, so that no way out leaves it held
        on_exit if (static_init_lock.lockOwner()) {
            static_init_lock.unlock();
        }
        if (no_wait) {
            if (static_init_lock.trylock() != 0) {
                return;
            }
        } else {
            # a cancellation is delivered after the wait, not by it
            defer_thread_cancel(sub () { static_init_lock.lock(); });
        }
        DataProvider::runStaticInit();
    }

    #! Runs the static initializers; the lock of the static initializers is held
    private static runStaticInit() {
        if (ilist) {
            # publish the active run before emptying the list, so a second reader never sees both an empty list and
            # no active run; StaticInitRun::tid is set first (without a fork generation) so cycle checks still find a
            # runner that forked, and a nested run by the lock owner keeps the outer run
            *bool running = Priv::_static_init_running;
            *int runner = Priv::StaticInitRun::tid;
            int fg = get_fork_generation();
            bool own_run = !Priv::StaticInitRun::run || Priv::StaticInitRun::run.fork_gen != fg;
            *Counter done;
            on_exit {
                Priv::_static_init_running = running;
                Priv::StaticInitRun::tid = runner;
                # as when the outermost initialization of an app ends (see DataProviderActionCatalog::popFrame())
                if (!running && !Priv::_lazy_frames && !Priv::_in_job) {
                    remove Priv::_host_job;
                }
                if (own_run && done) {
                    if (Priv::StaticInitRun::run.done == done) {
                        remove Priv::StaticInitRun::run;
                    }
                    done.dec();
                }
            }
            Priv::_static_init_running = True;
            Priv::StaticInitRun::tid = gettid();
            if (own_run) {
                done = new Counter(1);
                ++Priv::StaticInitRun::seq;
                Priv::StaticInitRun::run = {
                    "tid": gettid(),
                    "fork_gen": fg,
                    "done": done,
                };
            }
            # in this order: the thread that has the lock is found at any time
            remove Priv::StaticInitRun::waits{gettid().toString()};
            # the list is emptied first, so an initializer that checks static initialization again does not run the
            # others while it runs; if an initializer fails, or the thread is cancelled between two of them, those that
            # have not begun are restored ahead of any registered in the meantime (in on_error, which runs before the
            # on_exit above), so they are run by the next check instead of being lost
            # those that have not begun are kept where the child of a fork() finds them (see checkStaticInitFork())
            int depth = Priv::StaticInitRun::taken.size();
            push Priv::StaticInitRun::taken, extract ilist, 0;
            on_exit {
                splice Priv::StaticInitRun::taken, depth;
            }
            on_error {
                # with one operation: another thread can register an initializer at the same time
                splice ilist, 0, 0, Priv::StaticInitRun::taken[depth];
            }
            while (*code init = shift Priv::StaticInitRun::taken[depth]) {
                init();
            }
        }
    }

    #! Shuts down background services related to data providers
    /** Runs and removes every shutdown handler registered with registerShutdownHandler(); for the host's code, before
        the process exits

        @throw SANDBOX-REGISTRATION-ERROR code that a sandbox governs, also a trusted (governed) sandbox, and code that
        acts for it (such as a method of a class that sandboxed code declared, or host code that sandboxed code calls)
        cannot shut down the services: they are shared by every caller of the process, and the handlers are the host's
        code (Qore::SandboxManager::isProcessWideRegistrationAllowed(), which fails closed)

        @since DataProvider 3.0
    */
    static shutdown() [dom=PROCESS_CONTROL] {
        # the services and the registry of their handlers are process-wide, and the handlers are the code of the host,
        # which would run on the caller's thread (qore#8805)
        SandboxManager::checkProcessWideRegistration("shut down data provider services");
        DataProvider::checkNotRestricted("shut down data provider services", NOTHING);
        foreach hash<auto> i in ((remove smap).pairIterator()) {
            try {
                i.value();
            } catch (hash<ExceptionInfo> ex) {
                if (SandboxManager::isTerminalIoAllowed()) {
                    stderr.printf("Error in data provider shutdown handler %y: %s", i.key,
                        log_get_masked_exception_string(ex));
                }
            }
        }
    }

    #! Registers a handler to run when shutting down data provider services
    /** @param key a unique key for the shutdown handler
        @param handler the shutdown handler

        @since DataProvider 3.0
    */
    static registerShutdownHandler(string key, code handler) [dom=PROCESS_CONTROL] {
        # the handler would run later, on the thread that shuts the module down
        DataProvider::checkNotRestricted("register a shutdown handler", handler);
        if (smap{key}) {
            throw "SHUTDOWN-HANDLER-ERROR", sprintf("A shutdown handler with key %y has already been registered",
                key);
        }
        smap{key} = handler;
    }

    #! Deregisters a shutdown handler
    /** @param key the key used to register the shutdown handler

        @return True if the handler was deregistered, False if not (no such key)

        @throw SANDBOX-REGISTRATION-ERROR code that a sandbox governs, also a trusted (governed) sandbox, and code that
        acts for it cannot deregister a handler, as it cannot shut down the services (see shutdown()): the registry of
        the handlers is shared by every caller of the process, and a handler that it removed would not run when the
        host shuts the services down

        @note code that a trusted (governed) sandbox governs can register a handler that records no sandbox (see
        registerShutdownHandler()), but cannot deregister it: only the host removes a handler, also one that such code
        registered; the key stays taken until then

        @since DataProvider 3.0
    */
    static bool deregisterShutdownHandler(string key) [dom=PROCESS_CONTROL] {
        # process-wide: it changes what the module does for every caller, of other tenants and of trusted code; the
        # same rule as shutdown() (qore#8831)
        SandboxManager::checkProcessWideRegistration("deregister a data provider shutdown handler");
        DataProvider::checkNotRestricted("deregister a shutdown handler", NOTHING);
        return exists (remove smap{key});
    }

    #! Throws \c DATA-PROVIDER-CALLBACK-ERROR if the caller cannot change process-wide state with the given value
    /** Process-wide state changes what the module does for every caller, of other tenants and of trusted code, and
        process-wide code runs on their threads: code that is restricted or acts for restricted code cannot change it,
        also under a policy barrier, and no caller (whether governed by a trusted sandbox or ungoverned) may set a
        value that records the provenance of a sandbox, runs the code of a sandboxed Program, or holds unchecked
        builtin private data (Qore::SandboxManager::isProcessWideRegistrationAllowedFor(); qore#7745, qore#6948);
        governed trusted code creates such values in Qore::SandboxManager::callDetached().  Fails closed.

        @param what what the caller tried to do, for the error
        @param value the value set or registered; @ref nothing for a setting that stores no code or object, a removal
        or a read
    */
    private:internal static checkNotRestricted(string what, auto value) {
        # a value is checked and marked as registered: one that trusted sandboxed code created in
        # Qore::SandboxManager::callDetached() is accepted if it holds nothing that a sandbox governs (qore#6948)
        if (!(exists value
                ? SandboxManager::markProcessWideRegistrationOf(what, value)
                : SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING))) {
            throw "DATA-PROVIDER-CALLBACK-ERROR", sprintf("cannot %s: the caller is restricted or acts for restricted "
                "code, or the value records the provenance of a sandbox, runs the code of a sandboxed Program, or "
                "cannot be checked: it would change what the module does for other tenants and for trusted code",
                what);
        }
    }

    #! Sets the \a env_config_locked variable if not already set
    private static checkRequest() {
        if (!env_config_locked) {
            env_config_locked = True;
        }
    }

    #! Returns True if the modules of QORE_DATA_PROVIDERS are read from the environment of the process as it is now
    /** Only for code that may receive the host's secrets and that no sandbox governs: other code can change the
        environment of the process (setenv()), so for it the modules are those of the environment that the process
        started with (the module's \c ENV), which it cannot change; the code of the host can change the variable at
        run time (ex: ProviderIndex's workers), and a module that it names only then is loaded by the host's code, not
        by the trusted build of DataProviderEnvironmentProgramLoader (qore#7693)
    */
    private:internal static bool envModulesLive() {
        return SandboxManager::callerMayReceiveHostSecrets() && !SandboxManager::isSandboxed();
    }

    #! Returns the modules of QORE_DATA_PROVIDERS for the current caller (see envModulesLive())
    private:internal static list<string> envModuleList(bool live) {
        *string prov = live ? getenv("QORE_DATA_PROVIDERS") : env_data_providers;
        return prov ? prov.split(PathSep) : ();
    }

    #! Tries to load a module corresponding to the given factory
    private static *string tryGetFactoryModuleName(string name) {
        return DataProvider::tryGetModuleName(name, "get_data_provider_map", "data provider");
    }

    #! Tries to load a module corresponding to the given factory
    private static *string tryGetTypeModuleName(string name) {
        return DataProvider::tryGetModuleName(name, "get_type_provider_map", "type");
    }

    #! Tries to load a module corresponding to the given factory
    private static *string tryGetModuleName(string name, string func, string type) {
        list<string> pl = DataProvider::envModuleList(DataProvider::envModulesLive());
        if (pl) {
            foreach string mod in (pl) {
                # a typed receiver: the calls are resolved when the module is parsed
                Program p;
                try {
                    p = DataProviderEnvironmentProgramLoader::load(mod);
                } catch (hash<ExceptionInfo> ex) {
                    if (SandboxManager::isTerminalIoAllowed()) {
                        stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS module %y %s: %s: %s\n", mod, get_ex_pos(ex),
                            ex.err, ex.desc);
                    }
                    continue;
                }
                try {
                    hash<string, string> dmap = p.callFunction(func);
                    *string prov_mod = dmap{name};
                    if (prov_mod) {
                        return prov_mod;
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # ignore NO-FUNCTION error
                    if (ex.err != "NO-FUNCTION" && SandboxManager::isTerminalIoAllowed()) {
                        stderr.printf("ERROR: error in QORE_DATA_PROVIDERS module %y %s registration function: %s: "
                            "%s\n", mod, type, ex.err, ex.desc);
                    }
                }
            }
        }
    }

    #! Tries to load the given type
    private static *DataProviderTypeEntry tryLoadTypeFromPath(list<string> type_path) {
        string key = type_path[0 .. (type_path.size() - 2)].join("/");
        # sandboxed code loads no type module, neither a known one nor one of the environment (qore#9062)
        if (SandboxManager::isSandboxed()) {
            if (TypeMap{key}) {
                throw "PROVIDER-ERROR", sprintf("data provider type %y is not loaded and cannot be loaded from a "
                    "sandbox", type_path.join("/"));
            }
            return;
        }
        *string module_name = TypeMap{key} ?? DataProvider::tryGetTypeModuleName(key);
        if (!module_name) {
            return;
        }
        if (!DataProvider::tryLoad(module_name)) {
            return;
        }
        # now that the module has been loaded, try to return the type
        *DataProviderTypeEntry type_entry = type_cache.getRoot();
        map type_entry = type_entry.getChild($1), type_path, type_entry;
        return type_entry;
    }

    #! Try to load the given module
    private static bool tryLoad(string module_str, *bool init, *bool rethrow_exception) {
        return DataProviderModuleLoader::tryLoad(module_str, init, rethrow_exception);
    }

    #! Loads modules from the QORE_DATA_PROVIDERS environment variable
    private static *object loadFromEnvironment(string func, string type, *hash<SymbolInfo> info,
            *LoggerInterface logger,
            *code<nothing(hash<DataProviderEnvironmentLoadFailureInfo>)> failure_callback) {
        # load modules from the QORE_DATA_PROVIDERS environment variable
        list<string> pl = DataProvider::envModuleList(DataProvider::envModulesLive());
        if (pl) {
            # true once the symbol has been looked up for the modules whose registration is complete
            bool registered_checked;
            foreach string mod in (pl) {
                bool registration_module_loaded;
                {
                    AutoLock al(env_load_state_lock);
                    registration_module_loaded
                        = env_registration_module_map{mod} ?? False;
                }
                if (registration_module_loaded) {
                    # the module and its provider modules are loaded and registered already, so they are not loaded
                    # again, but the symbol is still looked up: a lookup that resolved nothing recorded the module, and
                    # every later lookup through it returned nothing (qore#7484); the lookup is not made for a
                    # module, so it is made once for all of the recorded modules
                    if (info && !registered_checked) {
                        registered_checked = True;
                        if (*object rv = DataProvider::checkSymbol(info, logger)) {
                            return rv;
                        }
                    }
                    continue;
                }
                # a typed receiver: the calls are resolved when the module is parsed
                Program p;
                try {
                    p = DataProviderEnvironmentProgramLoader::load(mod);
                } catch (hash<ExceptionInfo> ex) {
                    if (failure_callback) {
                        failure_callback(<DataProviderEnvironmentLoadFailureInfo>{
                            "phase": "registration-module",
                            "module": mod,
                            "error": ex.err,
                            "description": ex.desc,
                            "argument": ex.arg,
                        });
                    } else if (SandboxManager::isTerminalIoAllowed()) {
                        stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS module %y %s: %s: %s\n", mod,
                            get_ex_pos(ex), ex.err, ex.desc);
                    }
                    continue;
                }
                # the symbol is looked up outside of the load of the module: an exception of the lookup (ex: raised
                # by the data provider of a connection) reaches the caller, as it does for a recorded module and for a
                # provider module, and does not make the module invalid (qore#7484)
                if (info && (*object rv = DataProvider::checkSymbol(info, logger))) {
                    return rv;
                }
                hash<string, string> dmap;
                try {
                    dmap = p.callFunction(func);
                } catch (hash<ExceptionInfo> ex) {
                    # ignore NO-FUNCTION error
                    if (ex.err != "NO-FUNCTION") {
                        if (failure_callback) {
                            failure_callback(<DataProviderEnvironmentLoadFailureInfo>{
                                "phase": "registration-map",
                                "module": mod,
                                "error": ex.err,
                                "description": ex.desc,
                                "argument": ex.arg,
                            });
                        } else if (SandboxManager::isTerminalIoAllowed()) {
                            stderr.printf("ERROR: error in QORE_DATA_PROVIDERS module %y %s registration function: "
                                "%s: %s\n", mod, type, ex.err, ex.desc);
                        }
                        continue;
                    }
                }
                bool registration_complete = True;
                foreach string mod_str in (dmap.iterator()) {
                    bool provider_module_loaded;
                    {
                        AutoLock al(env_load_state_lock);
                        provider_module_loaded = mod_map{mod_str} ?? False;
                    }
                    if (provider_module_loaded) {
                        continue;
                    }
                    bool loaded = False;
                    try {
                        loaded = DataProvider::tryLoad(mod_str, NOTHING, True);
                    } catch (hash<ExceptionInfo> ex) {
                        registration_complete = False;
                        if (failure_callback) {
                            failure_callback(<DataProviderEnvironmentLoadFailureInfo>{
                                "phase": "provider-module",
                                "module": mod_str,
                                "error": ex.err,
                                "description": ex.desc,
                                "argument": ex.arg,
                            });
                        } else if (SandboxManager::isTerminalIoAllowed()) {
                            stderr.printf("ERROR: invalid QORE_DATA_PROVIDERS provider module %y %s: %s: %s\n",
                                mod_str, get_ex_pos(ex), ex.err, ex.desc);
                        }
                    }
                    if (loaded) {
                        {
                            AutoLock al(env_load_state_lock);
                            mod_map{mod_str} = True;
                        }
                        if (info && (*object rv = DataProvider::checkSymbol(info, logger))) {
                            return rv;
                        }
                    }
                }
                if (registration_complete) {
                    AutoLock al(env_load_state_lock);
                    env_registration_module_map{mod} = True;
                }
            }
        }
    }

    #! Returns True if an object of the given type has been loaded
    private static *object checkSymbol(hash<SymbolInfo> info, *LoggerInterface logger) {
        switch (info.type) {
            case "connection": {
                try {
                    object conn = call_function("get_connection", info.name);
                    # the logger is passed on only to an object that the caller may change (issue 6842)
                    if (logger && SandboxManager::isObjectOwnedByCaller(conn)) {
                        Logger::LoggerWrapper::setLoggerOf(conn, logger);
                    }
                    return info.subtype.val() ? conn.getDataProvider(info.subtype) : conn.getDataProvider();
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "CONNECTION-ERROR") {
                        rethrow;
                    }
                }

                # try to get a provider from a DB connection
                try {
                    # a datasource that a provider module that the host configured resolved is the host's choice,
                    # also for a caller whose sandbox does not allow raw datasources (qore#8361)
                    hash<auto> dsinfo = call_function("get_ds_string_ex", info.name);
                    Datasource ds = dsinfo.snapshot
                        ? dsinfo.snapshot.newDatasource()
                        : new Datasource(dsinfo.ds);
                    load_module("DbDataProvider");
                    return create_object("DbDataProvider", ds);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "NO-FUNCTION" && ex.err != "DATASOURCE-ERROR"
                        && ex.err != "DATASOURCE-PARSE-ERROR") {
                        rethrow;
                    }
                }
                break;
            }

            case "factory": {
                return DataProvider::getFactory(info.name);
            }

            default:
                throw "INVALID-SYMBOL-TYPE", sprintf("symbol type %y is unknown", info.type);
        }
    }

    #! Check if the object is from a module that has been subject to dependency injections
    private static bool checkInjection(object obj, hash<string, string> module_map) {
        *string module_name = Class::getClass(obj).getModuleName();
        return module_name && module_map{obj.className()} == module_name;
    }

    #! Returns a descriptive string for the given field reference argument
    /**
        @since DataProvider 3.3
    */
    static private string renderExpressionArg(hash<DataProviderFieldReference> ref,
            hash<string, hash<DataProviderExpressionInfo>> emap, *hash<DataProviderArgInfo> arg_info,
            *int context_prec) {
        # as the DPQL serializer writes it, so that the description and the DPQL read the same
        return DpqlSerializer::fieldReference(ref.field);
    }

    #! Returns a descriptive string for the given template reference argument
    /**
        @since DataProvider 3.3
    */
    static private string renderExpressionArg(hash<DataProviderTemplateReference> ref,
            hash<string, hash<DataProviderExpressionInfo>> emap, *hash<DataProviderArgInfo> arg_info,
            *int context_prec) {
        if (ref.raw) {
            return ref.raw;
        }
        return DpqlSerializer::templateReference(ref.tmpl_context, ref.tmpl_value);
    }

    #! Returns a descriptive string for the given expression argument
    /**
        @since DataProvider 3.3
    */
    static private string renderExpressionArg(hash<DataProviderExpression> exp,
            hash<string, hash<DataProviderExpressionInfo>> emap, *hash<DataProviderArgInfo> arg_info,
            *int context_prec) {
        *hash<DataProviderExpressionInfo> info = emap{exp.exp};
        if (!info) {
            throw "INVALID-EXPRESSION", sprintf("Expression %y not found in expression map", exp.exp);
        }
        # Parenthesised exactly when this argument's own operator binds LOOSER than the context it
        # is being rendered in — @ref DpqlSerializer::getArgumentContext() is the single answer to
        # that question, shared so the description and the DPQL cannot disagree.
        #
        # A caller that names no context gets @ref DPQL_PREC_PRIMARY, the tightest there is, which
        # parenthesises every operator: the behaviour this had everywhere before, kept for the
        # template renderer, which substitutes arguments into prose rather than into an expression.
        bool parens = info.type == DET_Operator
            && DpqlSerializer::getOperatorPrecedence(exp.exp) > (context_prec ?? DPQL_PREC_PRIMARY);
        string str;
        if (parens) {
            str = "(";
        }
        str += renderExpressionIntern(exp, emap);
        if (parens) {
            str += ")";
        }
        return str;
    }

    #! Returns a descriptive string for the given argument
    /**
        @since DataProvider 3.3
    */
    static private string renderExpressionArg(auto v, hash<string, hash<DataProviderExpressionInfo>> emap,
            *hash<DataProviderArgInfo> arg_info, *int context_prec) {
        if (!exists v) {
            if (!exists (v = arg_info.default_value)) {
                return "";
            }
        }
        # return any template references as-is
        if (v.typeCode() == NT_STRING && (v =~ /^\$[a-z][-a-z]+:({.*}|[a-zA-Z0-9_\.]+|'.*')$/)) {
            return v;
        }
        # strip YAML header (e.g., "%YAML 1.2\n--- " or "%YAML 1.2\n---\n") for inline rendering
        return regex_subst(trim(make_yaml(v)), "^%YAML [0-9.]+\\n---\\s*", "");
    }

    #! Renders the expression from the template
    /**
        @since DataProvider 3.3
    */
    static private string renderExpressionTemplate(hash<DataProviderExpressionInfo> info,
            hash<DataProviderExpression> exp, hash<string, hash<DataProviderExpressionInfo>> emap) {
        string str = info.render_template;
        if (str =~ /\$symbol/) {
            str = replace(str, "$symbol", info.symbol);
        }
        if (str =~ /\$args/) {
            str = replace(str, "$args", (foldl $1 + ", " + $2, (map renderExpressionArg($1, emap, info.arg_info[$#]),
                exp.args)));
        }
        # make direct substitutions for plain argument references
        foreach string t in (str =~ x/\$(arg\[[0-9]+\])/g) {
            softint n = (t =~ x/arg\[([0-9]+)\]/)[0];
            string argstr = renderExpressionArg(exp.args[n], emap, info.arg_info[n]);
            str = replace(str, "$" + t, argstr);
        }
        # look for substitutions with curly bracks and optional ternary expressions
        foreach string t in (str =~ x/\$\{(arg\[[0-9]+\](?:\s*\?[^:\}]*:[^\}]*)?)\}/) {
            (softint n, *string t0, *string t1) = (t =~ x/arg\[([0-9]+)\](?:\s*\?([^:]*):(.*))?$/);
            # an argument that was given is read as given, and its default only when it was not: the value of an
            # argument set to @ref False "False" is not its default, and the description must state what the
            # expression does.  This is the rule the expression evaluation applies to the same arguments
            auto given = exp.args[n];
            if (exists given ? given.val() : info.arg_info[n].default_value.val()) {
                str = replace(str, "${" + t + "}", t0);
            } else {
                str = replace(str, "${" + t + "}", t1);
            }
        }
        return str;
    }

    #! Deregisters a factory if an exception occurs during the other module's initialization
    private static deregisterFactory(string name) {
        DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
            factory_cache_lock.enter();
            on_exit factory_cache_lock.exit();

            *AbstractDataProviderFactory factory = remove factory_cache{name};
            if (!factory) {
                return False;
            }
            # the factory's QoreProgram may already be destroyed if module init failed;
            # handle PROGRAM-ERROR gracefully during rollback cleanup
            try {
                *string module_name = Class::getClass(factory).getModuleName();
                if (exists module_name) {
                    remove factory_module_map{factory.className()};
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "PROGRAM-ERROR") {
                    rethrow;
                }
            }
            return True;
        });
    }
}

#! The process-wide logger of the DataProvider module (not public: only the module's own code uses it)
/** Set by trusted code with DataProvider::setGlobalLogger(); the module's own code logs the messages that it produces
    for every caller here, also when it serves sandboxed code, so that they reach the logger that the host configured,
    while DataProvider::getGlobalLogger() does not hand the logger to sandboxed code (qore#6746)
*/
class DataProviderGlobalLogger {
    public {
        #! the logger, if any
        static *LoggerInterface logger;
    }

    #! Logs a message that the code of a data provider object produces with the process-wide logger, if one is set
    /** The message is formatted first, and its line breaks and other control characters are written as escapes
        (a tab is kept), so that no value in it, which a caller can choose (the name of an action, the text of an
        exception, the strings of a subclass), can start a line of its own that looks like another message in the
        host's log.  The code of an object of a class that sandboxed code declares (a subclass of a data provider class
        of a module) can make its messages what it wants, also through the module's methods that it inherits, which
        format its own values: such a message is marked with the Program of the object's class, the tenant whose code
        chose it, whichever code calls the object (qore#7110); the messages of an object of a class of a module or of
        the host keep their form, also when sandboxed code created the object or calls it

        @param obj the data provider object whose code produces the message
        @param level the level of the message
        @param fmt the format string of the message for @ref Qore::vsprintf() "vsprintf()"
        @param args the arguments of the format string
    */
    static logObjectArgs(object obj, Qore::Logger::LoggerLevel level, string fmt, *softlist<auto> args) {
        *LoggerInterface l = logger;
        if (!l) {
            return;
        }
        string msg = DataProviderGlobalLogger::escapeControl(DataProviderGlobalLogger::format(fmt, args));
        if (*int id = SandboxManager::getSandboxedProgramId(obj)) {
            msg = sprintf("[sandboxed Program %d] %s", id, msg);
        }
        l.logArgs(level, "%s", msg);
    }

    private:internal {
        #! The characters that escapeControl() escapes: the C0 control characters but a tab, DEL, the C1 control
        #! characters, the Unicode line and paragraph separators and the bidirectional control characters
        const EscapedCharPattern = "[\\x00-\\x08\\x0a-\\x1f\\x7f\\x{80}-\\x{9f}\\x{61c}\\x{200e}\\x{200f}"
            + "\\x{2028}-\\x{202e}\\x{2066}-\\x{2069}]";
    }

    #! Returns the formatted message; never raises an exception
    /** An argument that cannot be converted to the encoding of the format string gives the format string with the
        error instead
    */
    private:internal static string format(string fmt, *softlist<auto> args) {
        try {
            return vsprintf(fmt, args);
        } catch (hash<ExceptionInfo> ex) {
            try {
                return sprintf("%s (the arguments of the message cannot be formatted: %s)", fmt, ex.err);
            } catch (hash<ExceptionInfo> ex1) {
                return sprintf("<message that cannot be formatted: %s>", ex1.err);
            }
        }
    }

    #! Returns the string in UTF-8 with its line breaks and other control characters as escapes, but a tab
    /** CR and LF are written as \c "\\r" and \c "\\n", the other C0 control characters and DEL as \c "\\xNN", and
        the C1 control characters, the Unicode line and paragraph separators and the bidirectional control characters,
        which a log viewer or a terminal can act on, as \c "\\uNNNN"; a byte that is no character of the string's
        encoding is taken as its ISO-8859-1 character first.  A backslash is not escaped.  It takes time linear in the
        length of the string, and never raises an exception: a string that cannot be converted gives a fixed
        placeholder, so that logging never fails
    */
    private:internal static string escapeControl(string str) {
        try {
            if (!str.isEncodingValid()) {
                str = binary_to_string(binary(str), "ISO-8859-1");
            }
            str = convert_encoding(str, "UTF-8");
            # the common case: nothing to escape
            if (!regex(str, EscapedCharPattern)) {
                return str;
            }
            string rv = "";
            # the characters are taken in one pass, as indexing a string with multibyte characters scans it from its
            # start
            foreach string c in (str =~ x/(.)/gs) {
                int cp = c.getUnicode();
                if (cp == 10) {
                    rv += "\\n";
                } else if (cp == 13) {
                    rv += "\\r";
                } else if (cp != 9 && (cp < 0x20 || cp == 0x7f)) {
                    rv += sprintf("\\x%02x", cp);
                } else if ((cp >= 0x80 && cp <= 0x9f) || cp == 0x61c || cp == 0x200e || cp == 0x200f
                        || (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069)) {
                    rv += sprintf("\\u%04x", cp);
                } else {
                    rv += c;
                }
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("<message that cannot be logged: %s>", ex.err);
        }
    }
}

#! Reports only typed events to an active inspection, independently of the module logger
class DataProviderIndexDiagnostics {
    private:internal {
        static *hash<string, code> reporters = ProviderIndexUtil::getIndexDiagnosticReporters();
    }

    static report(ProviderIndexDiagnosticReason reason, *string module, *string app, *string action) {
        if (*hash<string, code> sinks = reporters) {
            sinks.add(reason, module, app, action);
        }
    }
}

#! Loads modules for the lookups of the DataProvider module (not public: only the module's own code uses it)
/** The public APIs that load every known factory module declare the \c PROCESS_CONTROL domain
    (DataProvider::registerKnownFactories()); a lookup that loads them for its caller, as DataProvider::getFactory()
    loads the module of a factory, uses this, also for code that is restricted from the domain (qore#6337)
*/
class DataProviderModuleLoader {
    #! Returns True if a provider index directory is configured in ProviderIndexUtil
    /** Delegates to @ref ProviderIndexUtil::ProviderIndexUtil::hasConfiguredIndexDir()
        "ProviderIndexUtil::hasConfiguredIndexDir()", using the exact same source of truth that the index reader
        (\c checkAppModule() / \c checkDataIndex()) uses: the process's startup \c QORE_PROVIDER_INDEX_DIR or a
        directory set through @ref ProviderIndexUtil::ProviderIndexUtil::setEnvironmentVariable()
        "ProviderIndexUtil::setEnvironmentVariable()".  Raw runtime \c setenv() / \c unsetenv() calls do not change
        \c ProviderIndexUtil's configuration, so the discovery gate and the index reader cannot diverge, and sandboxed
        or \c PO_NO_EXTERNAL_INFO callers ignore raw process environment mutations (qore#8930).
    */
    static bool hasProviderIndexDir() {
        return ProviderIndexUtil::hasConfiguredIndexDir();
    }

    #! Loads every known data provider factory module unless a provider index directory is configured or a sandbox
    #! governs the caller
    /** A sandboxed caller resolves applications and actions only from already-registered modules or from a provider
        index configured by the host; on a lookup miss without an index, it must not trigger loading every module in
        @ref DataProvider::FactoryModuleList (qore#8930, qore#9002).

        Uses @ref Qore::SandboxManager::isSandboxed() "SandboxManager::isSandboxed()" (enforced by
        @ref loadKnownFactories()) so every sandbox enforcement level — including
        @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY", resource-limit-only sandboxes with uncontrolled APIs allowed,
        policy barriers, and sandbox-owned objects — avoids mutating process-wide module state on a lookup miss.

        @return True if known factory modules were loaded, False if skipped because a provider index directory is
        configured or a sandbox governs the caller
    */
    static bool loadKnownFactoriesIfNoIndex() {
        if (DataProviderModuleLoader::hasProviderIndexDir()) {
            return False;
        }
        return DataProviderModuleLoader::loadKnownFactories();
    }

    #! Loads every known data provider factory module from @ref DataProvider::FactoryModuleList
    /** No-op returning @ref False when a sandbox governs the caller (qore#9002).  Unlike the explicit public API
        @ref DataProvider::registerKnownFactories() "DataProvider::registerKnownFactories()", this internal bulk
        discovery helper refuses sandboxed callers unconditionally (including
        @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY" sandboxes).

        Intentionally not cached across calls (qore#8930):
        - the module search path can change at runtime (\c %%prepend-module-path, \c %%append-module-path,
          \c ModuleManager::addModuleDir()) and cannot be observed from Qore code;
        - caching failed loads could carry a restricted caller's module-load failures over to later trusted callers;
        - \c DataProvider::registerKnownFactoriesWithReport() requires actual load failures on each call.

        @return True if known factory modules were loaded, False if skipped because a sandbox governs the caller
    */
    static bool loadKnownFactories() {
        if (SandboxManager::isSandboxed()) {
            return False;
        }
        map DataProviderModuleLoader::tryLoad($1, True), DataProvider::FactoryModuleList;
        return True;
    }

    #! Loads a module and rolls back the registrations that its initialization made if loading it fails
    /** The rollback closures added since the load started are run (all of them, even if one raises an exception) and
        the exception of the load is raised again.  The public ImplicitModuleTransaction API, which acts on the
        rollback closures of other loads too, declares \c PROCESS_CONTROL; the module's own loads for a lookup use
        this (qore#6337)

        @throw any exception raised while loading the module
    */
    static loadModule(string module_str) {
        if (!Priv::rb) {
            Priv::rb = new ImplicitModuleTransaction();
        }
        int sp = Priv::rb.savepointImpl();
        try {
            load_module(module_str);
            Priv::rb.commitImpl(sp);
        } catch (hash<ExceptionInfo> ex) {
            # the error of the load is the one raised
            try {
                Priv::rb.rollbackImpl(sp);
            } catch (hash<ExceptionInfo> rex) {
            }
            rethrow;
        }
    }

    #! Try to load the given module; see DataProvider::tryLoad()
    static bool tryLoad(string module_str, *bool init, *bool rethrow_exception) {
        # read directly: the messages of the module go to the host's logger also for sandboxed callers
        *LoggerInterface logger = DataProviderGlobalLogger::logger;
        try {
            if (logger) {
                logger.info("DataProvider loading module: %y", module_str);
            }
            # any partial registrations from the failed module are rolled back
            DataProviderModuleLoader::loadModule(module_str);
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (rethrow_exception) {
                rethrow;
            }
            # Discovery handles rethrown failures. Optional initialization probes log only at debug level.
            if (!init) {
                DataProviderIndexDiagnostics::report(ProviderIndexDiagnosticReason::ModuleLoadFailed, module_str);
            }
            # the error of a module can carry credentials, such as those of a connection that it opens: it is masked
            # (qore#9272)
            string err = sprintf("DataProvider load module %y: %s", module_str, log_get_masked_exception_string(ex));
            if (logger) {
                if (init) {
                    logger.debug("INIT: %s", err);
                } else {
                    logger.error("%s", err);
                }
            } else if (!init && SandboxManager::isTerminalIoAllowed()) {
                stderr.print(err + "\n");
            }
        }
        return False;
    }
}

#! Creates the Programs of the registration modules that the host configured with QORE_DATA_PROVIDERS (qore#7860)
/** Not public: only the module's own code uses it.  A Program that module code creates while restricted code is on the
    call stack takes the restrictions of that code: the Program is created, and the registration module loaded in it,
    in a trusted build, as the host's Program.  The build does only that: the module is a module name (no path) that
    \c QORE_DATA_PROVIDERS named when the process started, which it checks, and the registration maps are read
    and the provider modules loaded after the build returns, by the caller's code, governed by the caller's sandbox
    (the walk of the sandbox of the calling code, through the caller's Programs on the call stack); the
    functional-domain checks of the registration module's code have the options of its Program, as for any Program of
    the host.  Without the capability (the module was loaded first by code that may not use the \c UNCONTROLLED_API
    domain), the Program is created by the caller's code, and has its restrictions.
*/
class DataProviderEnvironmentProgramLoader {
    private:internal {
        #! the module names that the process configured, from the environment that it started with
        static list<string> modules = DataProviderEnvironmentProgramLoader::initModules();
        #! the trusted build capability, or nothing if it could not be created
        static *code build = DataProviderEnvironmentProgramLoader::initBuild();
    }

    #! returns a new Program with the data provider registration module loaded
    static Program load(string mod) {
        # another entry (a path, for example) is loaded by the caller's code: the Program, and a module that
        # is not library code, have the restrictions of the caller
        return (build && inlist(mod, modules))
            ? call_function(build, mod)
            : DataProviderEnvironmentProgramLoader::loadIntern(mod);
    }

    #! returns the module names that the process configured: those of the environment that the process started with
    #! (the module's \c ENV, which setenv() does not change, also if the module is initialized only after code changed
    #! the variable; qore#7693); the entries that are not module names (paths, for example) are left out: the
    #! capability never loads them
    private:internal static list<string> initModules() {
        try {
            *string v = ENV.QORE_DATA_PROVIDERS;
            return v ? (select v.split(PathSep), DataProviderEnvironmentProgramLoader::isModuleName($1)) : ();
        } catch (hash<ExceptionInfo> ex) {
            # no modules: the capability loads none
        }
        return ();
    }

    #! returns True if the entry is a module name, which the module path resolves, and not a path
    private:internal static bool isModuleName(string mod) {
        # "\z" and not "$", which also matches before a final newline
        return mod =~ /^[A-Za-z_][A-Za-z0-9_]*\z/;
    }

    #! creates the capability; the method is called by name, so that the module can be loaded by any Program
    private:internal static *code initBuild() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \DataProviderEnvironmentProgramLoader::buildIntern());
        } catch (hash<ExceptionInfo> ex) {
            # no capability: the Program is created by the caller's code
        }
    }

    #! the callback of the capability: only a module named in the environment that the process started
    #! with (the module Program's copy, which later setenv() calls do not change), and only library code
    private:internal static Program buildIntern(string mod) {
        if (!inlist(mod, modules)) {
            throw "DATA-PROVIDER-ERROR", sprintf("%y is not a data provider registration module that the process "
                "configured", mod);
        }
        # a module that is not library code is never loaded here (the trusted build refuses to load one), nor
        # used if it is loaded already
        Program p = DataProviderEnvironmentProgramLoader::loadIntern(mod);
        if (!(get_module_hash(){mod}.library ?? False)) {
            throw "DATA-PROVIDER-ERROR", sprintf("%y is not library code", mod);
        }
        return p;
    }

    private:internal static Program loadIntern(string mod) {
        Program p(PO_NO_USER_API);
        p.loadModule(mod);
        return p;
    }
}

# private hashdecls
hashdecl SymbolInfo {
    # symbol type
    string type;
    # symbol name
    string name;
    # subtype, if any
    *string subtype;
}
hashdecl FactoryInfo {
    # factory name
    string name;
    # path to final data provider in factory
    list<string> path_list;
    # factory options
    auto options;
}
}
