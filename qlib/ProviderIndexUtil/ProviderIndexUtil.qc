# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ProviderIndexUtil.qc module for indexing data providers

/*  ProviderIndexUtil.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the ProviderIndexUtil module
public namespace ProviderIndexUtil {
#! The environment variable for the provider index
public const ProviderIndexEnvVar = "QORE_PROVIDER_INDEX_DIR";

#! The environment variable that starts a process in index build mode
/** If set to a true value (ex: \c 1 or \c true), the process starts in index build mode, as if
    @ref ProviderIndexUtil::ProviderIndexUtil::setBuildMode() "ProviderIndexUtil::setBuildMode(True)" had been called
    before any provider module was loaded

    @since ProviderIndexUtil 1.2
*/
public const ProviderIndexBuildEnvVar = "QORE_PROVIDER_INDEX_BUILD";

#! The environment variable that makes index builds also write the canonical index file
/** If set to a true value (ex: \c 1 or \c true), every index written also includes the canonical index file
    (\c qore-data-index.yaml), as if
    @ref ProviderIndexUtil::ProviderIndexUtil::writeDataProviderIndex() "ProviderIndexUtil::writeDataProviderIndex()"
    had been called with \c write_canonical_yaml set; it is only a diagnostic and transition aid, since no reader
    needs the file.  It is read when the module is loaded.

    @since ProviderIndexUtil 1.2
*/
public const ProviderIndexCanonicalYamlEnvVar = "QORE_PROVIDER_INDEX_CANONICAL_YAML";

#! The environment variable that sets the largest canonical index file that is read
/** The value is a size in bytes; if unset or not a positive integer,
    @ref ProviderIndexUtil::DefaultMaxCanonicalIndexSize "DefaultMaxCanonicalIndexSize" is used.  It is read when the
    module is loaded, as the index is read for code that may not read the environment.

    @since ProviderIndexUtil 1.2
*/
public const ProviderIndexMaxCanonicalSizeEnvVar = "QORE_PROVIDER_INDEX_MAX_CANONICAL_BYTES";

#! The default size in bytes of the largest canonical index file that is read (128 MiB)
/** The canonical index file is parsed in full, which takes several times its size in memory, so a larger file is
    reported as an index read error with the \c PROVIDER-INDEX-TOO-LARGE code instead of being parsed

    @see ProviderIndexMaxCanonicalSizeEnvVar

    @since ProviderIndexUtil 1.2
*/
public const DefaultMaxCanonicalIndexSize = 128 * 1024 * 1024;

#! Version 3 records whether a canonical index file was published with the routing index; version 4 records the
#! actions declaring an alternative to their app's scheme connection; the checksum of version 5 covers the bytes of the
#! file itself before its last line, which holds the checksum (see design/provider-index-routing.md)
const RoutingIndexVersion = 5;
#! The first routing index version whose checksum covers the bytes of the file before its last line
const RoutingIndexFileChecksumVersion = 5;
#! The members of a routing index before version 5 that its checksum covers, in the order in which they were hashed
/** Before version 5, the checksum was the digest of the YAML of these members in this order, as emitted by the
    writer; they are verified with the text of their blocks in the file, so that the result never depends on how the
    current YAML emitter would serialize them
*/
const RoutingIndexLegacyChecksumKeys = ("factorymap", "appmap", "schememap", "version", "data_sha256", "data_size",
    "canonical_yaml", "metadata_cache_version", "metadata_cache_sha256", "altmap");
#! The members that every routing index before version 5 has
const RoutingIndexLegacyRequiredKeys = ("factorymap", "appmap", "schememap", "version", "routing_sha256");
#! Version 5 names each metadata cache file after the digest of its contents, so that publishing an index never
#! changes a file that the previous index references; version 6 records the info of the indexed data provider
#! factories in a file of its own that the manifest references; version 7 stores each distinct option type
#! description and field description of an app once, in tables of its chunk that the descriptions refer to by position;
#! version 8 records the action-level record of every action in a file of its own that the manifest references;
#! version 9 records the apps and actions that could not be initialized when the index was built in a file of its own
#! that the manifest references; version 10 stores the option type descriptions of an app as references into one type
#! table of the app, which describes each type with fields and each union type once (see IndexedTypeGraphForm)
const MetadataCacheVersion = 10;
#! The first metadata cache version whose chunks store the type descriptions of an app in tables
const MetadataCacheTypeTableVersion = 7;
#! The first metadata cache version that records the action summaries in a file of their own
const MetadataCacheActionSummaryVersion = 8;
#! The first metadata cache version that records the apps and actions that could not be initialized
const MetadataCacheFailureVersion = 9;
#! The first metadata cache version whose chunks store the option types of an app as references into one type table
const MetadataCacheTypeGraphVersion = 10;

#! The members of a serialized action that are not in its action summary
/** The options and the data provider info hold the type descriptions of the action; the others are not indexed, or
    only by earlier versions, or are internal to the module
*/
const ActionSummaryExcludedKeys = ("options", "data_provider_info", "output_type", "get_output_type",
    "get_options", "get_dynamic_options", IndexedTypeTableKey);

#! The key of a restored chunk's action that holds the chunk's type description tables until the action is restored
/** The key is removed when the action is restored, so it is never visible outside of the module
*/
const IndexedTypeTableKey = "type_table";
#! The earliest routing index and metadata cache versions that are read; they name the metadata cache files after
#! their apps
const MinRoutingIndexVersion = 2;
const MinMetadataCacheVersion = 4;

#! The mode used when creating the provider index directory
/** @note the execute bit is required, otherwise the directory cannot be traversed, and no index files in it can be
    read or written
*/
const IndexDirMode = 0755;

#! The mode used when creating provider index files
const IndexFileMode = 0644;

#! Data provider index
public hashdecl DataProviderIndexInfo {
    #! Factory to module map
    *hash<string, string> factorymap;

    #! App to module-name map; readers also accept explicit paths from legacy indexes
    *hash<string, hash<string, bool>> appmap;

    #! Scheme to module-name map; readers also accept explicit paths from legacy indexes
    *hash<string, hash<string, bool>> schememap;

    #! App to action map of the actions declaring an alternative to their app's scheme connection
    /** Each action whose metadata has a \c connection_alternative key is recorded as @ref True; the declaration
        itself is validated by its consumer.  @ref nothing if the index does not record the declarations, because
        it was published by an earlier version of this module.

        @see ProviderIndexUtil::tryGetConnectionAlternativeActions()

        @since ProviderIndexUtil 1.2
    */
    *hash<string, hash<string, bool>> altmap;

    #! Factory to factory info map
    /** The info of each indexed data provider factory as returned by
        \c DataProvider::AbstractDataProviderFactory::getInfoAsData() with type information, which is plain data;
        the unique keys in its type descriptions do not depend on the process that built the index.

        Every factory in \c factorymap that was registered when the index was built has an entry; a factory in
        \c factorymap without one registered none.  @ref nothing if the index does not record factory info, because
        it was published by an earlier version of this module, or its writer did not provide it.

        @see ProviderIndexUtil::tryGetIndexedFactoryInfo()

        @since ProviderIndexUtil 1.2
    */
    *hash<string, hash<auto>> factoryinfomap;

    #! App to app info map
    *hash<string, hash<auto>> appinfomap;

    #! Maps apps to actions to action info hashes
    /** When read, values are \c DataProvider::DataProviderIndexedActionInfo hashes.

        @note Dynamic action callbacks and output types are omitted.  Since ProviderIndex 1.2, each option's type
        is described by plain data in \c type_info; readers convert primitive type names from earlier indexes.  The
        option types of an app are described with one type table: a \c type_info that refers to its types
        (\c DataProvider::DataTypeInfo::type_ref) gives the table in \c DataProvider::DataTypeInfo::type_graph
    */
    *hash<string, hash<string, hash<auto>>> actioninfomap;

    #! Maps app actions to action info hashes
    /** When read, values are \c DataProvider::DataProviderIndexedActionInfo hashes.
    */
    *hash<string, hash<auto>> top_actioninfomap;

    #! Maps apps to the failures that made the app or some of its actions unavailable when the index was built
    /** Each failure has the members of @ref ProviderIndexFailureInfo, the app's own failures first, then those of
        its actions in action name order.  An app that could not be initialized at all has no info in
        \c appinfomap; an app whose actions failed is indexed with the actions that did not fail.

        Written to and read from the metadata cache only, not the canonical index file, which earlier versions of
        this module read; @ref nothing if the index does not record failures, because it was published by an earlier
        version of this module, or its writer did not provide them.

        @see ProviderIndexUtil::getIndexedFailures()

        @since ProviderIndexUtil 1.2
    */
    *hash<string, list<hash<auto>>> failuremap;
}

#! An app or action that could not be initialized when the data provider index was built
/** The app or action is unavailable in the index: an app whose own initialization failed has no info in the index,
    unless it registered its info before failing, and an action that failed is not in the index.  The other apps and
    actions of the index are not affected.

    @see ProviderIndexUtil::getIndexedFailures()

    @since ProviderIndexUtil 1.2
*/
public hashdecl ProviderIndexFailureInfo {
    #! The unit that failed: \c app, \c action, or \c scheme (the app's connection scheme is not registered)
    string kind;

    #! The app name
    string app;

    #! The action name, for an action failure
    *string action;

    #! The phase in which the failure occurred
    /** One of:
        - \c registration: the app's or action's initialization raised an error
        - \c expected-inventory: the app or action was declared, but was not registered by its initialization
        - \c publication: the app has no module path, or its connection scheme is not registered
        - \c serialize-action-metadata: the action's metadata is not plain data
    */
    string phase;

    #! The original error code
    string error;

    #! The original error description
    string description;

    #! The name of the module that registered the app or action, if known
    *string module;
}

#! The default maximum number of diagnostic records that one inspection returns
/** @see ProviderIndexUtil::ProviderIndexUtil::inspect()

    @since ProviderIndexUtil 1.3
*/
public const DefaultMaxDiagnostics = 100;

#! The largest maximum number of diagnostic records that an inspection can be given
/** @since ProviderIndexUtil 1.3 */
public const MaxDiagnosticsLimit = 1000;

#! The severity of a diagnostic record
/** @see ProviderIndexDiagnosticInfo

    @since ProviderIndexUtil 1.3
*/
public enum ProviderIndexDiagnosticSeverity {
    #! A problem that does not stop the work that reported it
    Warning = "warning",

    #! A failure of part of the work that reported it
    Error = "error",
}

#! The reason of a diagnostic record
/** The set of reasons is closed: each reason has a fixed severity and a fixed, short text that the module owns (see
    @ref ProviderIndexDiagnosticInfo::text "ProviderIndexDiagnosticInfo::text"), so a record never carries an error
    description, a path or any other value of the environment or of a provider.

    @see ProviderIndexDiagnosticInfo

    @since ProviderIndexUtil 1.3
*/
public enum ProviderIndexDiagnosticReason {
    #! \c Warning: the type of an option of an indexed action cannot be read from the index
    OptionTypeUnreadable = "option-type-unreadable",

    #! \c Warning: the description of an option type of an action does not restore an equivalent type
    OptionTypeMismatch = "option-type-mismatch",

    #! \c Warning: index worker processes were requested, but MessagePack support is not available, so the index is
    #! built in the calling process
    WorkerFallbackSingleProcess = "worker-fallback-single-process",

    #! \c Warning: the index was published with apps or actions that could not be initialized
    IndexPublishedWithFailures = "index-published-with-failures",

    #! \c Warning: the optional metadata cache of the index could not be written
    MetadataCacheWriteFailed = "metadata-cache-write-failed",

    #! \c Warning: the optional routing index could not be written
    RoutingIndexWriteFailed = "routing-index-write-failed",

    #! \c Warning: the index directory could not be scanned for stale index files
    StaleIndexScanFailed = "stale-index-scan-failed",

    #! \c Warning: a stale index file could not be removed
    StaleIndexFileRemoveFailed = "stale-index-file-remove-failed",

    #! \c Warning: the staging directory of an index build with worker processes could not be removed
    StagingDirRemoveFailed = "staging-dir-remove-failed",

    #! \c Warning: the index directory is not configured
    IndexDirNotConfigured = "index-dir-not-configured",

    #! \c Warning: the index directory cannot be created
    IndexDirCreateFailed = "index-dir-create-failed",

    #! \c Warning: the index directory is not a directory
    IndexDirNotDirectory = "index-dir-not-directory",

    #! \c Warning: the index directory is not readable, writable, and traversable by the current user
    IndexDirNotAccessible = "index-dir-not-accessible",

    #! \c Error: a published index cannot be read
    IndexReadFailed = "index-read-failed",

    #! \c Error: a data provider module cannot be loaded
    ModuleLoadFailed = "module-load-failed",

    #! \c Error: the request type for action options cannot be determined
    RequestTypeFailed = "request-type-failed",

    #! \c Error: the options of an action cannot be determined
    ActionOptionsFailed = "action-options-failed",

    #! \c Error: a framework action cannot be registered
    ActionRegistrationFailed = "action-registration-failed",

    #! \c Error: the output type of an action cannot be resolved
    ActionOutputFailed = "action-output-failed",

    #! \c Error: app or action metadata cannot be cached or restored
    CatalogMetadataFailed = "catalog-metadata-failed",

    #! \c Error: the info of an app cannot be read from the index
    AppMetadataUnreadable = "app-metadata-unreadable",

    #! \c Error: the actions of an app cannot be read from the index
    ActionsUnreadable = "actions-unreadable",

    #! \c Error: an action cannot be read from the index
    ActionUnreadable = "action-unreadable",

    #! \c Error: the summary of an action cannot be read from the index
    ActionSummaryUnreadable = "action-summary-unreadable",

    #! \c Error: an app could not be initialized when the index was built
    AppUnavailable = "app-unavailable",

    #! \c Error: an action could not be initialized when the index was built
    ActionUnavailable = "action-unavailable",

    #! \c Error: an app or action that discovery expected is not registered
    ExpectedIdentityMissing = "expected-identity-missing",

    #! \c Error: a discovery source, a factory, or an index worker failed
    DiscoveryFailed = "discovery-failed",
}

#! One structured diagnostic record of an inspection
/** A record names what is wrong with a closed \c reason, a \c severity and a short \c text that the module
    owns.  It never holds the description of an exception, an argument of a message, a connection URL, a file path or
    a value of a tenant: the identifiers are those of the registration that the diagnostic is about.

    @see ProviderIndexDiagnosticsInfo

    @since ProviderIndexUtil 1.3
*/
public hashdecl ProviderIndexDiagnosticInfo {
    #! The closed reason code
    ProviderIndexDiagnosticReason reason;

    #! The severity; it is fixed by the reason
    ProviderIndexDiagnosticSeverity severity;

    #! A short explanation of the reason; it is fixed by the reason and owned by this module
    string text;

    #! The canonical name of the provider module, if the diagnostic is about one and it is known
    *string module;

    #! The canonical name of the app, if the diagnostic is about one and it is known
    /** A global diagnostic, such as the fallback to a single-process build, has no app */
    *string app;

    #! The canonical name of the action, if the diagnostic is about one and it is known
    *string action;
}

#! The diagnostic records of one inspection
/** @see ProviderIndexUtil::ProviderIndexUtil::inspect()

    @since ProviderIndexUtil 1.3
*/
public hashdecl ProviderIndexDiagnosticsInfo {
    #! The records, in the order in which they were reported, at most \c limit of them
    /** A record that was reported before, with the same reason, module, app and action, is not repeated */
    list<hash<ProviderIndexDiagnosticInfo>> records = ();

    #! The number of different records that were reported, including those that are not in \c records
    /** An inspection tracks at most four times
        @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit" different records that are reported to it;
        the different records reported after that are not counted.  The records that the index workers of a build
        counted and did not return, and the invalid records that they returned, are added to it: a worker returns at
        most @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit" records and its count of the others
        is taken up to four times that limit, so with workers this can be greater than the number of records that
        the inspection tracks, and records counted by different workers may be the same.  Without workers, this is
        the least number of different records that were reported.  It is never greater than four million
        (@ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit" times four times that limit)
    */
    int total = 0;

    #! @ref True if \c total is greater than the number of \c records, because the limit was reached
    bool truncated = False;

    #! The maximum number of records
    int limit = DefaultMaxDiagnostics;
}

#! The result of an inspection
/** @see ProviderIndexUtil::ProviderIndexUtil::inspect()

    @since ProviderIndexUtil 1.3
*/
public hashdecl ProviderIndexInspectionInfo {
    #! The value that the inspected code returned, if it did not raise an exception
    auto result;

    #! The exception that the inspected code raised, if any; the diagnostics are given in both cases
    *hash<ExceptionInfo> exception;

    #! The diagnostic records reported by the inspected code
    hash<ProviderIndexDiagnosticsInfo> diagnostics;
}

#! Index info
public hashdecl ProviderIndexInfo {
    #! Path to the index file
    /** The canonical index file (\c qore-data-index.yaml) if it was written, otherwise the routing index
        (\c qore-routing-index.yaml), which identifies the published index; for code that may not read external
        information, the name of the file in the index directory (see @ref providerindexutil_external_info)
    */
    string path;

    #! Size of the index file
    /** The size of the canonical index file if it was written, otherwise the total size of the routing index and
        the metadata cache files
    */
    int size;

    #! Elapsed time to create the Index
    date delta;

    #! Summary info for the indexing operation
    hash<auto> summary;
}

#! A published data provider index read from its routing index and metadata cache
/** @since ProviderIndexUtil 1.2
*/
public hashdecl SerializedDataProviderIndexInfo {
    #! The \c factorymap, \c appmap, \c schememap, \c altmap, \c factoryinfomap, \c failuremap, \c appinfomap, and \c actioninfomap members of the index
    /** App and action metadata is in the serialized form stored in the index, as in the YAML written by
        @ref ProviderIndexUtil::dumpIndexYaml() "ProviderIndexUtil::dumpIndexYaml()", except that an option type
        description that refers to the types of its app's type table gives the table in \c type_graph, which the
        YAML holds once per app in \c typegraphmap; \c altmap, \c factoryinfomap, and \c failuremap are only
        present if the index records them
    */
    *hash<auto> index;

    #! The SHA-256 digest of the routing index
    /** The routing index holds the index maps and records the digests of the metadata cache manifest, which
        records the digest of each app's metadata, and of any canonical index file published with it, so this
        digest identifies the complete index
    */
    string sha256;

    #! The total size in bytes of the files read
    int size;
}

#! Internal context for reconstructing typed provider metadata
hashdecl MetadataDeserializeContext {
    TypedHash app_info_th;
    TypedHash conn_opt_th;
    TypedHash action_info_th;
    TypedHash action_summary_th;
    TypedHash option_info_th;
    TypedHash type_info_th;
    TypedHash field_info_th;
    TypedHash type_opt_info_th;
    TypedHash constraint_info_th;
    TypedHash path_vars_th;
    TypedHash dp_info_th;
    TypedHash dp_opt_info_th;
    TypedHash dp_exp_info_th;
    TypedHash mapper_key_info_th;
    TypedHash dp_msg_info_th;
    TypedHash dp_sig_info_th;
    TypedHash dp_arg_info_th;
    TypedHash sensitive_entries_th;
    TypedHash conn_pres_src_th;
    TypedHash read_only_opt_th;
    # the processing and billing metadata of apps and actions (qore#6736)
    TypedHash processing_th;
    TypedHash billing_th;
    hash<auto> type_map;
    # the descriptions of the types in type_map
    hash<auto> type_info_map;
    hash<auto> shape_map;
    *hash<auto> ui_view_map;
    # DataProvider::getIndexedInfo(), which converts the data provider info of a registered action
    code get_indexed_dp_info;
    # the DataProvider::DataTypeGraphBuilder for the option types of registered actions, if they are described with
    # type tables
    *object type_builder;
    # DataProvider::DataProviderInfoOptionMembers
    list<string> dp_option_members;
}

#! Versioned routing sidecar for a data provider index
hashdecl DataProviderRoutingIndexInfo {
    int version;
    # the digest of the canonical file, if one was published with the routing index
    *string data_sha256;
    # the size of the canonical file; while it is unchanged and the file is not newer than the routing index, the
    # canonical file is not read to verify its digest
    *int data_size;
    # set if a canonical file was published with the routing index (version 3); a version 2 routing index was
    # always published with one
    *bool canonical_yaml;
    # the checksum of the routing index; from version 5 the digest of the bytes of the file before its last line
    string routing_sha256;
    *int metadata_cache_version;
    *string metadata_cache_sha256;
    *hash<string, string> factorymap;
    *hash<string, hash<string, bool>> appmap;
    *hash<string, hash<string, bool>> schememap;
    # the actions declaring an alternative to their app's scheme connection (version 4)
    *hash<string, hash<string, bool>> altmap;
}

#! The parts of a routing index file
hashdecl RoutingIndexParts {
    # the text before the last line, including the line feed that ends it
    string body;
    # the checksum on the last line
    string sha256;
}

#! Integrity metadata for one app-specific metadata cache chunk
hashdecl DataProviderMetadataCacheChunkInfo {
    int size;
    string sha256;
    # the app's serialized info, so that listing the apps never reads the chunks (manifest version 4)
    *hash<auto> info;
}

#! Versioned manifest for app-specific metadata cache chunks
hashdecl DataProviderMetadataCacheManifest {
    int version;
    hash<string, DataProviderMetadataCacheChunkInfo> apps;
    # the size and digest of the file holding the info of the indexed factories (version 6), with the members of
    # DataProviderMetadataCacheChunkInfo; not set if the index does not record it; a nested hashdecl member is not
    # converted when the unpacked manifest is cast
    *hash<auto> factories;
    # the size and digest of the file holding the action summaries of every app (version 8), with the members of
    # DataProviderMetadataCacheChunkInfo; not set if the index does not record them
    *hash<auto> actions;
    # the size and digest of the file holding the failures of the apps and actions that could not be initialized
    # (version 9), with the members of DataProviderMetadataCacheChunkInfo; not set if the index does not record them
    *hash<auto> failures;
}

#! A published index's routing index and metadata cache manifest, verified
hashdecl CompactIndexInfo {
    hash<DataProviderRoutingIndexInfo> routing;
    # the routing index as read, whose digest identifies the index
    binary routing_data;
    hash<DataProviderMetadataCacheManifest> manifest;
    # the total size of the routing index and the manifest
    int size;
}

#! Result of loading deferred raw metadata
hashdecl RawMetadataIndexResult {
    *hash<DataProviderIndexInfo> index;
    bool complete;
    #! the metadata could not all be read: the result is degraded
    bool failed = False;
}

#! The result of reloading the published data provider index
/** @see ProviderIndexUtil::reloadIndex()

    @since ProviderIndexUtil 1.2
*/
public hashdecl ProviderIndexReloadInfo {
    #! @ref True if the published index was read and is now used by the process
    /** @ref False if it could not be read, in which case the process keeps using the index it used before, and the
        error is in \c error
    */
    bool reloaded = False;

    #! The digest of the routing index of the index now in use
    /** This is the digest returned for the index by
        @ref ProviderIndexUtil::ProviderIndexUtil::getSerializedDataProviderIndexSource() "ProviderIndexUtil::getSerializedDataProviderIndexSource()";
        @ref nothing if no index is published, or if the index was read from its canonical index file
    */
    *string sha256;

    #! The digest of the routing index of the index used before the reload, if any
    *string previous_sha256;

    #! The sorted names of the apps in the index read that were not in the previous index
    list<string> added = ();

    #! The sorted names of the apps in the previous index that are not in the index read
    list<string> removed = ();

    #! The sorted names of the apps in both indexes whose metadata or module dependencies are different
    /** An app is also reported as changed if its metadata in the two indexes cannot be compared; see
        @ref ProviderIndexUtil::ProviderIndexUtil::reloadIndex() "ProviderIndexUtil::reloadIndex()"
    */
    list<string> changed = ();

    #! The error reading the published index, if it was not reloaded
    /** The error is also reported by
        @ref ProviderIndexUtil::ProviderIndexUtil::getIndexReadError() "ProviderIndexUtil::getIndexReadError()",
        and given to code that may not read external information as it is there
    */
    *string error;
}

#! The in-memory state of a data provider index as read from its files
hashdecl IndexStateInfo {
    # the routing maps of the index; its metadata maps are empty
    hash<DataProviderIndexInfo> index;
    # serialized app and action metadata not yet materialized
    hash<string, hash<auto>> raw_appinfomap = {};
    hash<string, hash<string, hash<auto>>> raw_actioninfomap = {};
    # set if the metadata is read from the metadata cache or the canonical index file when needed
    bool deferred = False;
    *string metadata_cache_sha256;
    *int metadata_cache_version;
    *hash<DataProviderMetadataCacheManifest> manifest;
    bool manifest_checked = False;
    # the digest of the routing index, if the index was read from it
    *string sha256;
    # the apps of an index read from its canonical index file
    *hash<string, bool> canonical_apps;
}

#! The scope that is active in the current thread, if any (not public: only the module's own code uses it)
/** A diagnostic that the module reports is given to the scope of the thread that runs the code that reports it, and
    to the scopes that enclose it, so that overlapping inspections in different threads never share records.

    A scope is only made by ProviderIndexUtil::inspect() and ProviderIndexUtil::runWithDiagnostics(), which end it
    before they return, so a scope never outlives the call that made it, and no code outside the module has a scope
    (qore#8838): code that runs inside an inspection can neither read its records nor stay attached to the thread
    after it.  The variable is not kept per Program for this reason: a scope encloses only what runs in the call of
    the code that made it, and that code sees the records only of its own call.
*/
thread_local *ProviderIndexDiagnosticScope active_diagnostic_scope;

#! The number of different records that a scope tracks
/** A scope keeps a fixed-size digest of each different record that is reported to it, up to this many, so that its
    size does not depend on how many different records are reported; a record reported after that is not counted (see
    @ref ProviderIndexDiagnosticsInfo::total "total").  It is also the most that a scope takes from the count of
    records that an index worker left out, which never counts more.
*/
const MaxTrackedDiagnostics = MaxDiagnosticsLimit * 4;

#! The largest total of an inspection
/** The counts that index workers return are added to the total, so that a build with many workers could otherwise
    make it grow without bound; it stops at this value (see @ref ProviderIndexDiagnosticsInfo::total "total").
*/
const MaxDiagnosticsTotal = MaxTrackedDiagnostics * MaxDiagnosticsLimit;

#! The reasons of the diagnostic records: their severity, their text, and whether they are about the host
/** The key of each reason is its value as a @ref ProviderIndexDiagnosticReason; its value is a hash with the
    reason as \c reason, its @ref ProviderIndexDiagnosticSeverity as \c severity, its fixed text as \c text, and
    \c host, which is @ref True for a reason that is about the host (its index directory, its index files or the
    files of a build): it is only recorded for a scope whose creator may read external information (see
    @ref providerindexutil_external_info).

    @since ProviderIndexUtil 1.3
*/
public const DiagnosticReasons = {
    "option-type-unreadable": {
        "reason": ProviderIndexDiagnosticReason::OptionTypeUnreadable,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the type of an option of an indexed action cannot be read from the index; the index must be "
            "recreated",
        "host": False,
    },
    "option-type-mismatch": {
        "reason": ProviderIndexDiagnosticReason::OptionTypeMismatch,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the description of an option type of an indexed action does not restore an equivalent type",
        "host": False,
    },
    "worker-fallback-single-process": {
        "reason": ProviderIndexDiagnosticReason::WorkerFallbackSingleProcess,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "MessagePack support is not available; the index is built in the calling process instead of with "
            "worker processes",
        "host": False,
    },
    "index-published-with-failures": {
        "reason": ProviderIndexDiagnosticReason::IndexPublishedWithFailures,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the index was published with apps or actions that could not be initialized and are unavailable in it",
        "host": False,
    },
    "metadata-cache-write-failed": {
        "reason": ProviderIndexDiagnosticReason::MetadataCacheWriteFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the optional metadata cache of the index could not be written",
        "host": True,
    },
    "routing-index-write-failed": {
        "reason": ProviderIndexDiagnosticReason::RoutingIndexWriteFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the optional routing index could not be written",
        "host": True,
    },
    "stale-index-scan-failed": {
        "reason": ProviderIndexDiagnosticReason::StaleIndexScanFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the index directory could not be scanned for stale index files",
        "host": True,
    },
    "stale-index-file-remove-failed": {
        "reason": ProviderIndexDiagnosticReason::StaleIndexFileRemoveFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "a stale index file could not be removed",
        "host": True,
    },
    "staging-dir-remove-failed": {
        "reason": ProviderIndexDiagnosticReason::StagingDirRemoveFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the staging directory of the index build could not be removed",
        "host": True,
    },
    "index-dir-not-configured": {
        "reason": ProviderIndexDiagnosticReason::IndexDirNotConfigured,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the index directory is not configured",
        "host": True,
    },
    "index-dir-create-failed": {
        "reason": ProviderIndexDiagnosticReason::IndexDirCreateFailed,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the index directory cannot be created",
        "host": True,
    },
    "index-dir-not-directory": {
        "reason": ProviderIndexDiagnosticReason::IndexDirNotDirectory,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the configured index directory is not a directory",
        "host": True,
    },
    "index-dir-not-accessible": {
        "reason": ProviderIndexDiagnosticReason::IndexDirNotAccessible,
        "severity": ProviderIndexDiagnosticSeverity::Warning,
        "text": "the index directory is not readable, writable, and traversable by the current user",
        "host": True,
    },
    "index-read-failed": {
        "reason": ProviderIndexDiagnosticReason::IndexReadFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the published index cannot be read",
        "host": True,
    },
    "module-load-failed": {
        "reason": ProviderIndexDiagnosticReason::ModuleLoadFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "a data provider module cannot be loaded",
        "host": False,
    },
    "catalog-metadata-failed": {
        "reason": ProviderIndexDiagnosticReason::CatalogMetadataFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "app or action metadata cannot be cached or restored",
        "host": False,
    },
    "action-output-failed": {
        "reason": ProviderIndexDiagnosticReason::ActionOutputFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the output type of an action cannot be resolved",
        "host": False,
    },
    "action-registration-failed": {
        "reason": ProviderIndexDiagnosticReason::ActionRegistrationFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "a framework action cannot be registered",
        "host": False,
    },
    "action-options-failed": {
        "reason": ProviderIndexDiagnosticReason::ActionOptionsFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the options of an action cannot be determined",
        "host": False,
    },
    "request-type-failed": {
        "reason": ProviderIndexDiagnosticReason::RequestTypeFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the request type for action options cannot be determined",
        "host": False,
    },
    "app-metadata-unreadable": {
        "reason": ProviderIndexDiagnosticReason::AppMetadataUnreadable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the info of an app cannot be read from the index",
        "host": False,
    },
    "actions-unreadable": {
        "reason": ProviderIndexDiagnosticReason::ActionsUnreadable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the actions of an app cannot be read from the index",
        "host": False,
    },
    "action-unreadable": {
        "reason": ProviderIndexDiagnosticReason::ActionUnreadable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "an action cannot be read from the index and is omitted",
        "host": False,
    },
    "action-summary-unreadable": {
        "reason": ProviderIndexDiagnosticReason::ActionSummaryUnreadable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the summary of an action cannot be read from the index and is omitted",
        "host": False,
    },
    "app-unavailable": {
        "reason": ProviderIndexDiagnosticReason::AppUnavailable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the app could not be initialized when the index was built and is unavailable in it",
        "host": False,
    },
    "action-unavailable": {
        "reason": ProviderIndexDiagnosticReason::ActionUnavailable,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "the action could not be initialized when the index was built and is unavailable in it",
        "host": False,
    },
    "expected-identity-missing": {
        "reason": ProviderIndexDiagnosticReason::ExpectedIdentityMissing,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "an app or action that discovery expected is not registered",
        "host": False,
    },
    "discovery-failed": {
        "reason": ProviderIndexDiagnosticReason::DiscoveryFailed,
        "severity": ProviderIndexDiagnosticSeverity::Error,
        "text": "a discovery source, a factory, or an index worker failed",
        "host": False,
    },
};

#! Collects the diagnostic records that the module reports in the current thread while the scope is active
/** Not public: only ProviderIndexUtil::inspect() and ProviderIndexUtil::runWithDiagnostics() make a scope, and they
    end it before they return (qore#8838).

    A scope is for one inspection: it starts collecting when it is created, in the thread that creates it, and stops
    when it is ended with end().  The records that the module reports in that thread meanwhile, by
    @ref ProviderIndexUtil::ProviderIndexUtil "ProviderIndexUtil" and by \c ProviderIndex, are given to it, and to the
    scopes that enclose it; the records of other threads, and so of overlapping inspections, are not.  The records
    that the module's worker processes report are given to the scope of the build that started them.

    The scope holds at most the number of records that it was created with; it counts the others in
    @ref ProviderIndexDiagnosticsInfo::total "total".  A record that was already reported with the same reason,
    module, app and action is not counted again.
*/
class ProviderIndexDiagnosticScope {
    private:internal {
        #! protects the members
        Mutex m();

        #! the records, in the order in which they were reported
        list<hash<ProviderIndexDiagnosticInfo>> records = ();

        #! the digests of the records that were reported, at most MaxTrackedDiagnostics of them
        hash<string, bool> seen = {};

        #! the number of different records that were reported
        int total = 0;

        #! the maximum number of records
        int limit;

        #! @ref True if the creator of the scope may read external information
        bool external;

        #! the scope that was active in the thread when this one was created
        *ProviderIndexDiagnosticScope parent;

        #! @ref True until end() is called
        bool active = True;

        #! the thread that created the scope
        int tid;
    }

    #! Creates the scope and makes it the active scope of the current thread
    /** @param limit the maximum number of records that the scope holds, from 1 to
        @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit"

        @throw INVALID-ARGUMENT \a limit is out of range
    */
    constructor(int limit = DefaultMaxDiagnostics) {
        if (limit < 1 || limit > MaxDiagnosticsLimit) {
            throw "INVALID-ARGUMENT", sprintf("the maximum number of diagnostic records must be from 1 to %d; got "
                "%d", MaxDiagnosticsLimit, limit);
        }
        self.limit = limit;
        # a record about the host is given only to the creator that may read the host's external information
        external = SandboxManager::callerMayReadExternalInfo();
        tid = gettid();
        parent = active_diagnostic_scope;
        active_diagnostic_scope = self;
    }

    #! Ends the collection: the scope that was active before this one becomes the active scope of the thread again
    /** Does nothing if the scope was ended already; the records stay available.  The scopes that were made after this
        one in its thread and are still active are ended too, so that no scope outlives the one that encloses it
        (qore#8838).  The scopes are made and ended by the same call in the thread that makes them; called in another
        thread, end() only stops the collection.
    */
    end() {
        defer_thread_cancel(sub () {
            {
                m.lock();
                on_exit m.unlock();
                if (!active) {
                    return;
                }
                active = False;
            }
            if (gettid() != tid) {
                return;
            }
            # end the scopes that were made after this one in this thread, then restore the scope that encloses it
            *ProviderIndexDiagnosticScope scope = active_diagnostic_scope;
            list<ProviderIndexDiagnosticScope> inner = ();
            while (scope && scope !== self) {
                push inner, scope;
                scope = scope.getParent();
            }
            if (!scope) {
                # this scope is not in the chain of the thread's active scope: it was ended already by the end() of the
                # scope that encloses it
                return;
            }
            map $1.stop(), inner;
            active_diagnostic_scope = parent;
        });
    }

    #! Returns the scope that was active in the thread when this one was created
    *ProviderIndexDiagnosticScope getParent() {
        return parent;
    }

    #! Stops the collection without changing the active scope of the thread; for end()
    stop() {
        defer_thread_cancel(sub () {
            m.lock();
            on_exit m.unlock();
            active = False;
        });
    }

    #! Returns the records that were reported so far
    hash<ProviderIndexDiagnosticsInfo> getDiagnostics() {
        m.lock();
        on_exit m.unlock();
        return <ProviderIndexDiagnosticsInfo>{
            "records": records,
            "total": total,
            "truncated": total > records.size(),
            "limit": limit,
        };
    }

    #! Reports a diagnostic to the scope and to the scopes that enclose it
    /** Called by ProviderIndexUtil::addDiagnostic().  The record has the severity and the text of the reason, and
        the identifiers are shortened and cleaned: a module name that is a path, which an index written by an earlier
        version can give, or that is not the syntax of a module name, is left out.  Does nothing for a reason that is
        about the host if the creator of the scope may not read external information.

        @param reason the reason
        @param module the canonical module name, if known
        @param app the canonical app name, if known
        @param action the canonical action name, if known
    */
    report(ProviderIndexDiagnosticReason reason, *string module, *string app, *string action) {
        *hash<auto> meta = DiagnosticReasons{reason.toString()};
        if (!meta) {
            return;
        }
        *ProviderIndexDiagnosticScope enclosing;
        {
            m.lock();
            on_exit m.unlock();
            enclosing = parent;
            if (active && (!meta.host || external)) {
                hash<ProviderIndexDiagnosticInfo> record = <ProviderIndexDiagnosticInfo>{
                    "reason": meta.reason,
                    "severity": meta.severity,
                    "text": meta.text,
                    "module": ProviderIndexDiagnosticScope::cleanModule(module),
                    "app": ProviderIndexDiagnosticScope::clean(app),
                    "action": ProviderIndexDiagnosticScope::clean(action),
                };
                # a fixed-size digest, so that the size of the scope does not depend on the identifiers
                string key = SHA256(sprintf("%s\n%s\n%s\n%s", record.reason.toString(), record.module ?? "",
                    record.app ?? "", record.action ?? ""));
                # a record that is not tracked once the scope tracks as many as it may is not counted, so that a
                # record reported here is never counted twice: without the counts of index workers (merge()), the
                # total is then the least number of different records reported
                if (!seen{key} && seen.size() < MaxTrackedDiagnostics) {
                    seen{key} = True;
                    total = ProviderIndexDiagnosticScope::addCount(total, 1);
                    if (records.size() < limit) {
                        records += record;
                    }
                }
            }
        }
        if (enclosing) {
            enclosing.report(reason, module, app, action);
        }
    }

    #! Adds the records that another process or thread returned, given as plain data
    /** Called by ProviderIndexUtil::mergeDiagnostics() for the code that runs the index workers.  The records are
        checked as if they were reported here: a record with an unknown reason, or that is not a hash, is counted but
        not kept, and so is each record that the sender left out, according to its \c total.  A sender holds at most
        @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit" records and counts at most
        MaxTrackedDiagnostics: the records after that many and the count above it are not taken (qore#8838).

        @param diagnostics the diagnostics of the sender, as returned by getDiagnostics() and sent as plain data
    */
    merge(auto diagnostics) {
        if (diagnostics.typeCode() != NT_HASH) {
            return;
        }
        int sent = 0;
        int invalid = 0;
        if (diagnostics.records.typeCode() == NT_LIST) {
            foreach auto record in (diagnostics.records) {
                if (sent == MaxDiagnosticsLimit) {
                    break;
                }
                ++sent;
                if (record.typeCode() == NT_HASH && record.reason.typeCode() == NT_STRING
                        && DiagnosticReasons{record.reason}) {
                    report(DiagnosticReasons{record.reason}.reason,
                        record.module.typeCode() == NT_STRING ? record.module : NOTHING,
                        record.app.typeCode() == NT_STRING ? record.app : NOTHING,
                        record.action.typeCode() == NT_STRING ? record.action : NOTHING);
                } else {
                    ++invalid;
                }
            }
        }
        # the records that the sender counted and did not send, from 0 to the most that a sender can count
        int omitted = 0;
        if (diagnostics.total.typeCode() == NT_INT && diagnostics.total > sent) {
            omitted = diagnostics.total - sent;
            if (omitted > MaxTrackedDiagnostics) {
                omitted = MaxTrackedDiagnostics;
            }
        }
        addOmitted(omitted + invalid);
    }

    #! Counts records that were not kept
    private:internal addOmitted(int count) {
        if (count <= 0) {
            return;
        }
        *ProviderIndexDiagnosticScope enclosing;
        {
            m.lock();
            on_exit m.unlock();
            enclosing = parent;
            if (active) {
                total = ProviderIndexDiagnosticScope::addCount(total, count);
            }
        }
        if (enclosing) {
            enclosing.addOmitted(count);
        }
    }

    #! Returns the sum of two counts that are not negative, or MaxDiagnosticsTotal if it is larger (qore#8838)
    static private:internal int addCount(int total, int count) {
        return count > MaxDiagnosticsTotal - total ? MaxDiagnosticsTotal : total + count;
    }

    #! Returns an identifier on one line and shortened
    static private:internal *string clean(*string value) {
        if (!value.val()) {
            return;
        }
        value = regex_subst(value, "[\\x00-\\x1f\\x7f]", " ", RE_Global);
        return value.length() > 256 ? value.substr(0, 256) : value;
    }

    #! Returns a module name, or @ref nothing for a path or another text that is not a module name
    /** A module name has only ASCII letters and digits, \c _, \c :, \c . and \c -, and does not end with the
        extension of a module file (qore#8838).
    */
    static private:internal *string cleanModule(*string value) {
        if (!value.val() || value !~ /^[A-Za-z0-9_:.\-]+$/ || value =~ /\.(qm|qmod)$/i) {
            return;
        }
        return ProviderIndexDiagnosticScope::clean(value);
    }
}

#! The main utility class
public class ProviderIndexUtil {
    public {}

    private:internal {
        #! All functional domains, for SandboxManager::isCallerRestricted()
        const AllDomains = foldl $1 | $2, (map $1.toInt(), keys DomainCodeMap);

        #! Global data provider index
        static *hash<DataProviderIndexInfo> index;

        #! Initialized flag
        static bool initialized;

        #! Initialization-in-progress flag
        static bool initializing;

        #! Thread currently initializing the data provider index
        static *int initializing_tid;

        #! Serialized metadata retained until the corresponding app is requested
        static hash<string, hash<auto>> raw_appinfomap = {};
        static hash<string, hash<string, hash<auto>>> raw_actioninfomap = {};

        #! Shared metadata deserialization context
        static *hash<MetadataDeserializeContext> metadata_context;
        static bool metadata_initialized;
        static bool metadata_initializing;
        static *int metadata_initializing_tid;

        #! Per-app metadata materialization state
        static hash<string, bool> app_metadata_initialized = {};
        static hash<string, int> app_metadata_initializing = {};
        static hash<string, bool> action_metadata_initialized = {};
        static hash<string, int> action_metadata_initializing = {};

        #! Deferred full-index metadata loading state
        static bool raw_metadata_deferred;
        static bool raw_metadata_loading;
        static *int raw_metadata_loading_tid;
        static hash<string, bool> raw_metadata_app_loaded = {};
        #! Set when the info of every app has been loaded from the metadata cache; their actions are still deferred
        static bool raw_metadata_apps_loaded;

        #! Validated manifest digest set only by serialized index initialization and immutable after initialization
        static *string metadata_cache_sha256;
        #! The version of the validated manifest, which determines the names of the metadata cache files
        static *int metadata_cache_version;
        static *hash<DataProviderMetadataCacheManifest> metadata_cache_manifest;
        static bool metadata_cache_manifest_checked;

        #! Set when the factory info of the index has been read, or found not to be recorded; the info is then in
        #! \c index.factoryinfomap
        static bool factory_info_checked;

        #! Set when the failures recorded by the index have been read, or found not to be recorded; they are then in
        #! \c index.failuremap
        static bool failure_info_checked;

        #! All apps loaded flag
        static bool apps_loaded;

        #! Set of modules that have been successfully loaded; used to avoid calling load_module() which acquires
        #! the global module lock even when a module is already loaded
        static hash<string, bool> loaded_module_cache = {};

        #! The last error encountered when reading the published data provider index, if any
        /** This is set when the index exists but could not be read (ex: a permissions problem or a corrupt file);
            it is not set when no index has been created yet
        */
        static *string index_read_error;

        #! Index build mode flag; while set, the published index is never read
        static bool build_mode = parse_boolean(ENV{ProviderIndexBuildEnvVar});

        #! The generation of the in-memory index state, incremented whenever the state is replaced
        /** A lookup that materializes metadata and then reads it retries if the generation changed in between, so
            it never combines the state of two indexes
        */
        static int index_generation = 0;

        #! The digest of the routing index of the index in use, if it was read from its routing index
        static *string index_sha256;

        #! The apps of the index in use, if it was read from its canonical index file
        static *hash<string, bool> canonical_apps;

        #! Set while the index is reloaded; reloads are serialized
        static bool reloading = False;

        #! The thread reloading the index
        static *int reload_tid;

        #! The last error reading the index while it is reloaded; only set by the reloading thread
        static *string reload_read_error;

        #! App info added to the cache by the process, kept when the index is reloaded
        static hash<string, hash<auto>> live_appinfomap = {};

        #! Actions added to the cache by the process, as indexed actions, kept when the index is reloaded
        static hash<string, hash<string, hash<auto>>> live_actioninfomap = {};

        #! Apps removed from the cache by the process, whose indexed metadata stays hidden when the index is reloaded
        static hash<string, bool> removed_apps = {};

        #! The action summaries of the indexed actions, by app and action; read when they are first needed
        /** Actions added to the cache by the process and apps removed from it are applied when the summaries are
            returned
        */
        static hash<string, hash<string, hash<auto>>> action_summaries = {};

        #! Set when the action summaries of the index in use have been read
        static bool action_summaries_loaded;

        #! The action summaries of the actions added to the cache by the process, kept when the index is reloaded
        static hash<string, hash<string, hash<auto>>> live_action_summaries = {};

        #! The indexed actions of each app that have been restored on their own, or that could not be restored
        /** Their serialized form stays in \c raw_actioninfomap until all the actions of their app are restored, so
            that the order of the app's actions is kept, and because the actions of an app share its type
            description tables
        */
        static hash<string, hash<string, bool>> action_restored = {};
    }

    private:internal {
        #! Global mutex
        static Mutex m();

        #! Condition for threads waiting for data provider index initialization
        static Condition init_cond();

        static Condition metadata_init_cond();

        #! Condition for threads waiting for a reload to finish
        static Condition reload_cond();

        #! Global logger
        static *LoggerInterface logger;

        #! The capability that reads the files of the configured index for code that a sandbox governs, or
        #! @ref NOTHING
        /** Created when the module is loaded; see initIndexFileReader().  Kept where no subclass can read it.
        */
        static *code index_file_reader = ProviderIndexUtil::initIndexFileReader();

        #! Makes what the module keeps for every caller as library code; see initSharedBuild()
        static *code shared_build = ProviderIndexUtil::initSharedBuild();

        #! The configured index directory (@ref ProviderIndexEnvVar), or @ref NOTHING if none is configured
        /** Read from the environment when the module is loaded, and set by setEnvironmentVariable(): the module serves
            callers that may not read the environment, which is external information (qore#9153)
        */
        static *string configured_index_dir = ENV{ProviderIndexEnvVar};

        #! The value of @ref ProviderIndexMaxCanonicalSizeEnvVar when the module was loaded; see
        #! getMaxCanonicalIndexSize()
        /** Read when the module is loaded, as the index is read for callers that may not read the environment
            (qore#9153)
        */
        static *string max_canonical_size_setting = ENV{ProviderIndexMaxCanonicalSizeEnvVar};

        #! The value of @ref ProviderIndexCanonicalYamlEnvVar when the module was loaded; see
        #! writeDataProviderIndexByApp()
        static *string canonical_yaml_setting = ENV{ProviderIndexCanonicalYamlEnvVar};

        #! The number of failed reads of the published index; see keepsRead()
        static int read_failures = 0;

        #! Set when the error reported by getIndexReadError() is that of a read that was not kept for the process;
        #! see keepsRead()
        static bool unkept_read_error;

%ifdef QoreDebug
        #! For tests (debug builds only): called by the capability with the path of an index file after it was
        #! checked and before it is opened; see setIndexFileOpenTestHook()
        static *code index_file_open_test_hook;

        #! For tests (debug builds only): returns the path of the temporary file of an index file that is written;
        #! see setTempPathTestHook()
        static *code<string(string)> temp_path_test_hook;
%endif
    }

    #! Enters or leaves index build mode
    /** A process building the data provider index loads every provider it indexes, so it never needs the published
        index; reading it would only load the provider modules it lists and hold its metadata in memory while the
        index that replaces it is built.  In build mode, lookups behave as if no index had been published: app,
        factory, and scheme lookups load no modules from the index, and no cached app or action metadata is read
        from it.

        The in-memory index state is discarded whenever the mode changes, so that entering build mode releases any
        index already read, and leaving it lets the next lookup read the index that has just been published.

        @param build @ref True to enter build mode, @ref False to leave it

        @return the previous mode

        @par Example:
        @code{.py}
bool build_mode = ProviderIndexUtil::setBuildMode(True);
on_exit ProviderIndexUtil::setBuildMode(build_mode);
        @endcode

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        @note \c ProviderIndex::createDataProviderIndex()
        enters build mode itself; an embedder that loads provider modules before it, or that loads modules whose
        initialization looks up providers, should enter build mode first, or set the @ref ProviderIndexBuildEnvVar
        environment variable for the process

        @since ProviderIndexUtil 1.2
    */
    static bool setBuildMode(bool build) [dom=PROCESS_CONTROL] {
        # in build mode, the published index is not read (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::setBuildMode", "set the build mode of");
        m.lock();
        on_exit m.unlock();
        bool rv = build_mode;
        if (build != build_mode) {
            # a reload reads the published index, which build mode never does
            while (reloading) {
                if (reload_tid == gettid()) {
                    throw "PROVIDER-INDEX-ERROR", "cannot change the index build mode while the data provider "
                        "index is being reloaded in the same thread";
                }
                reload_cond.wait(m);
            }
            waitForIndexReaders("change the index build mode");
            build_mode = build;
            resetIndexState();
        }
        return rv;
    }

    #! Waits until no thread is reading the index into the in-memory index state; must be called with the lock held
    /** @param action what the caller is doing, for the exception

        @throw PROVIDER-INDEX-ERROR the calling thread is reading the index
    */
    static private:internal waitForIndexReaders(string action) {
        # do not replace the state while another thread is reading the index into it
        while (initializing || raw_metadata_loading || metadata_initializing || app_metadata_initializing
                || action_metadata_initializing) {
            if (initializing_tid == gettid() || raw_metadata_loading_tid == gettid()
                    || metadata_initializing_tid == gettid() || hasThread(app_metadata_initializing)
                    || hasThread(action_metadata_initializing)) {
                throw "PROVIDER-INDEX-ERROR", sprintf("cannot %s while the data provider index is being read in "
                    "the same thread", action);
            }
            if (initializing) {
                init_cond.wait(m);
            } else {
                metadata_init_cond.wait(m);
            }
        }
    }

    #! Returns @ref True if the current thread is one of the threads in the given map of names to thread IDs
    static private:internal bool hasThread(hash<string, int> tids) {
        int tid = gettid();
        foreach int t in (tids.iterator()) {
            if (t == tid) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if MessagePack support is available
    /** The metadata cache and the results of index workers are written with MessagePack; without it, an index is
        published as its routing index and its canonical index file, which then holds the only copy of the metadata,
        and it is built in the calling process.

        MessagePack support is available if the \c msgpack module was available when this module was parsed or, for
        a compiled module, compiled.

        @return @ref True if MessagePack support is available

        @since ProviderIndexUtil 1.2
    */
    static bool hasMessagePack() {
%ifdef NoMsgPack
        return False;
%else
        return True;
%endif
    }

    #! Returns @ref True if the process is in index build mode
    /** @return @ref True if the process is in index build mode, in which case the published index is never read

        @note It also serves code that may not read external information, although the mode can be set with the
        @ref ProviderIndexBuildEnvVar environment variable: the mode decides whether the lookups of such code find
        the published index, so it can tell the mode from them in any case

        @see setBuildMode()

        @since ProviderIndexUtil 1.2
    */
    static bool inBuildMode() {
        return build_mode;
    }

    #! Discards the in-memory index state; the next lookup initializes it again; must be called with the lock held
    /** The cache edits made by the process are discarded too
    */
    static private:internal resetIndexState() {
        remove index;
        initialized = False;
        raw_appinfomap = {};
        raw_actioninfomap = {};
        app_metadata_initialized = {};
        action_metadata_initialized = {};
        raw_metadata_deferred = False;
        raw_metadata_app_loaded = {};
        raw_metadata_apps_loaded = False;
        remove metadata_cache_sha256;
        remove metadata_cache_version;
        remove metadata_cache_manifest;
        metadata_cache_manifest_checked = False;
        factory_info_checked = False;
        failure_info_checked = False;
        apps_loaded = False;
        remove index_sha256;
        remove canonical_apps;
        live_appinfomap = {};
        live_actioninfomap = {};
        removed_apps = {};
        action_summaries = {};
        action_summaries_loaded = False;
        live_action_summaries = {};
        action_restored = {};
        ++index_generation;
    }

    #! Makes the given index state the in-memory index state; must be called with the lock held
    /** The cache edits made by the process are applied to the new state, so an app, action, or removal from the
        cache is not lost when the index is read or reloaded
    */
    static private:internal installIndexState(hash<IndexStateInfo> state) {
        index = state.index;
        raw_appinfomap = state.raw_appinfomap;
        raw_actioninfomap = state.raw_actioninfomap;
        app_metadata_initialized = {};
        action_metadata_initialized = {};
        raw_metadata_deferred = state.deferred;
        raw_metadata_app_loaded = {};
        raw_metadata_apps_loaded = False;
        metadata_cache_sha256 = state.metadata_cache_sha256;
        metadata_cache_version = state.metadata_cache_version;
        metadata_cache_manifest = state.manifest;
        metadata_cache_manifest_checked = state.manifest_checked;
        factory_info_checked = False;
        failure_info_checked = False;
        apps_loaded = False;
        index_sha256 = state.sha256;
        canonical_apps = state.canonical_apps;
        action_summaries = {};
        action_summaries_loaded = False;
        action_restored = {};
        initialized = True;
        ++index_generation;

        # a removed app's indexed metadata stays hidden, even if it has been added again since
        foreach string app in (keys removed_apps) {
            remove raw_appinfomap{app};
            remove raw_actioninfomap{app};
            app_metadata_initialized{app} = True;
            action_metadata_initialized{app} = True;
            remove index.altmap{app};
        }
        foreach hash<auto> i in (live_appinfomap.pairIterator()) {
            index.appinfomap{i.key} = i.value;
            remove raw_appinfomap{i.key};
            app_metadata_initialized{i.key} = True;
        }
        # the indexed actions of an app are merged with the actions added by the process when they are restored
        foreach hash<auto> i in (live_actioninfomap.pairIterator()) {
            foreach hash<auto> action in (i.value.iterator()) {
                setCachedActionIntern(action);
            }
        }
    }

    #! Sets the given indexed action in the in-memory index; must be called with the lock held
    static private:internal setCachedActionIntern(hash<auto> action) {
        index.actioninfomap{action.app}{action.action} = action;
        index.top_actioninfomap{action.app + "/" + action.action} = action;
        # an index that does not record the declarations is not completed by one action
        if (exists index.altmap) {
            if (declaresConnectionAlternative(action)) {
                index.altmap{action.app}{action.action} = True;
            } else if (index.altmap{action.app}) {
                remove index.altmap{action.app}{action.action};
                if (!index.altmap{action.app}) {
                    remove index.altmap{action.app};
                }
            }
        }
    }

    #! Merges the indexed actions of an app with the actions already in the cache; must be called with the lock held
    /** @param app the app name
        @param actions the app's indexed actions

        Actions added by the process win over indexed actions with the same name
    */
    static private:internal mergeIndexedActions(string app, *hash<auto> actions) {
        index.actioninfomap{app} = (actions ?? {}) + (index.actioninfomap{app} ?? {});
        foreach hash<auto> action in (index.actioninfomap{app}.pairIterator()) {
            index.top_actioninfomap{app + "/" + action.key} = action.value;
        }
    }

    #! Returns any error encountered while reading the published data provider index
    /** @return the description of the error encountered when trying to read the data provider index, if any, as
        \c "<code>: <description>"; @ref nothing is returned if the index was read successfully or if no index has
        been created yet

        Callers can use this to distinguish an unreadable or corrupt index (which silently degrades the set of
        known apps and factories) from a system where no index has been created at all.  The error is reported when
        the routing index, the metadata cache manifest, or the metadata of any app cannot be read or does not match
        the digest recorded for it, and when the canonical index file cannot be read, or is larger than
        @ref getMaxCanonicalIndexSize() (\c PROVIDER-INDEX-TOO-LARGE); the metadata of an app is read when it is
        first needed, so an error can be reported after the index has been initialized.

        The description of the error names the index files, so code that may not read external information gets the
        error code with a description that does not (see @ref providerindexutil_external_info).

        @par Example:
        @code{.py}
if (*string err = ProviderIndexUtil::getIndexReadError()) {
    log(LoggerLevel::LevelError, "the data provider index is unavailable: %s", err);
}
        @endcode
    */
    static *string getIndexReadError() {
        return getCallerIndexError(index_read_error);
    }

    #! Reloads the published data provider index
    /** Reads the index currently published, as after it has been regenerated, and makes the process use it in place
        of the index it read before; a process otherwise reads the published index once, when it is first needed.

        The routing index and the metadata cache manifest of the published index are read and verified before the
        process uses the index; the metadata of each app is read when it is first needed, as when the index is first
        read.  If the index cannot be read, the process keeps using the index it used before, and the error is
        returned and reported by @ref getIndexReadError().

        The index is replaced atomically: the metadata of the index is never mixed with that of the index used
        before, and lookups in other threads never fail because the index is reloaded; a lookup that started before
        the index was replaced returns its result from the index used before, or from the reloaded index.

        App info and actions added to the cache with @ref addAppToCache() and @ref addActionToCache() are kept, and
        apps removed from the cache with @ref removeCachedApp() stay removed; modules already loaded stay loaded.

        The apps whose metadata has changed are reported, so that state derived from their metadata can be
        refreshed: an app is reported as changed if its metadata or module dependencies are different, or if its
        metadata in the two indexes cannot be compared, which is the case if either index was read from its canonical
        index file, or if the metadata cache manifest of the index used before was not read and is no longer
        published.  No app is reported if the routing index of the two indexes is identical.

        @return the result of the reload; see @ref ProviderIndexReloadInfo

        @throw PROVIDER-INDEX-ERROR the process is in index build mode (see @ref setBuildMode()), in which the
        published index is never read, or the calling thread is reading the index or reloading it

        @par Example:
        @code{.py}
# regenerate the index, then use it in the running process
hash<ProviderIndexReloadInfo> info = ProviderIndexUtil::reloadIndex();
if (!info.reloaded) {
    throw "INDEX-ERROR", sprintf("the regenerated index cannot be read: %s", info.error);
}
map refreshTools($1), info.added + info.changed;
map removeTools($1), info.removed;
        @endcode

        @note A reload can fail if the index is published again while it is read, since the files of an index that
        is replaced are removed; it can then be reloaded again

        @see getIndexSha256()

        @since ProviderIndexUtil 1.2
    */
    static hash<ProviderIndexReloadInfo> reloadIndex() [dom=PROCESS_CONTROL] {
        # the index used before is read first, so that its changes can be reported
        checkDataIndex();

        # the index used before, for the changes
        bool old_initialized;
        *string old_sha256;
        *hash<string, hash<string, bool>> old_appmap;
        *hash<DataProviderMetadataCacheManifest> old_manifest;
        bool old_manifest_checked;
        *string old_metadata_cache_sha256;
        *int old_metadata_cache_version;
        *hash<string, bool> old_canonical_apps;
        {
            m.lock();
            on_exit m.unlock();
            if (build_mode) {
                throw "PROVIDER-INDEX-ERROR", "cannot reload the data provider index in index build mode, in which "
                    "the published index is never read";
            }
            while (reloading) {
                if (reload_tid == gettid()) {
                    throw "PROVIDER-INDEX-ERROR", "cannot reload the data provider index while it is being reloaded "
                        "in the same thread";
                }
                reload_cond.wait(m);
            }
            waitForIndexReaders("reload the data provider index");
            # build mode cannot be entered while the index is reloaded
            if (build_mode) {
                throw "PROVIDER-INDEX-ERROR", "cannot reload the data provider index in index build mode, in which "
                    "the published index is never read";
            }
            reloading = True;
            reload_tid = gettid();
            remove reload_read_error;

            old_initialized = initialized;
            if (initialized) {
                old_sha256 = index_sha256;
                old_appmap = index.appmap;
                old_manifest = metadata_cache_manifest;
                old_manifest_checked = metadata_cache_manifest_checked;
                old_metadata_cache_sha256 = metadata_cache_sha256;
                old_metadata_cache_version = metadata_cache_version;
                old_canonical_apps = canonical_apps;
            }
        }
        # also in a cancelled thread, which gets no lock: later reloads wait for the end of this one
        on_exit defer_thread_cancel(sub () {
            m.lock();
            on_exit m.unlock();
            reloading = False;
            remove reload_tid;
            remove reload_read_error;
            reload_cond.broadcast();
        });

        hash<string, *string> old_apps = {};
        if (old_initialized) {
            # the manifest of the index used before is read if it has not been read yet; its files are removed when
            # an index is published, in which case its apps cannot be compared
            if (!old_manifest_checked && old_metadata_cache_sha256) {
                old_manifest = readMetadataCacheManifestFile(old_metadata_cache_sha256,
                    old_metadata_cache_version ?? MetadataCacheVersion, False);
            }
            old_apps = getIndexAppDigests(old_manifest, old_canonical_apps, old_appmap);
        }

        hash<IndexStateInfo> state = readIndexState(True);

        m.lock();
        on_exit m.unlock();
        # set only in this thread
        if (*string err = reload_read_error) {
            # the process keeps using its index
            index_read_error = err;
            unkept_read_error = False;
            return <ProviderIndexReloadInfo>{
                "sha256": index_sha256,
                "previous_sha256": index_sha256,
                "error": getCallerIndexError(err),
            };
        }

        hash<ProviderIndexReloadInfo> rv = <ProviderIndexReloadInfo>{
            "reloaded": True,
            "sha256": state.sha256,
            "previous_sha256": old_sha256,
        };
        # the same routing index identifies the same index
        if (!old_sha256 || old_sha256 != state.sha256) {
            hash<string, *string> new_apps = getIndexAppDigests(state.manifest, state.canonical_apps,
                state.index.appmap);
            foreach string app in (sort(keys new_apps)) {
                if (!old_apps.hasKey(app)) {
                    rv.added += app;
                } else if (!exists old_apps{app} || old_apps{app} != new_apps{app}
                        || (old_appmap{app} ?? {}) != (state.index.appmap{app} ?? {})) {
                    rv.changed += app;
                }
            }
            foreach string app in (sort(keys old_apps)) {
                if (!new_apps.hasKey(app)) {
                    rv.removed += app;
                }
            }
        }

        # the state is not replaced while another thread is reading the index into it
        waitForIndexReaders("reload the data provider index");
        # complete also in a cancelled thread
        defer_thread_cancel(nothing sub () {
            installIndexState(state);
        });
        remove index_read_error;
        unkept_read_error = False;
        logDiagnostic(LoggerLevel::LevelInfo, "Reloaded the data provider index %y (previous index %y): %d app(s) added, %d "
            "removed, %d changed", rv.sha256, rv.previous_sha256, rv.added.size(), rv.removed.size(),
            rv.changed.size());
        return rv;
    }

    #! Returns the digest of the routing index of the data provider index used by the process
    /** The published index is read first if the process has not read it yet.

        @return the digest of the routing index of the index used by the process, which is the digest returned for
        the index by @ref getSerializedDataProviderIndexSource(); @ref nothing if no index is published, if the
        index was read from its canonical index file, or if the process is in index build mode

        @par Example:
        @code{.py}
# reload the index if it has been published again since the process read it
*hash<SerializedDataProviderIndexInfo> published =
    ProviderIndexUtil::getSerializedDataProviderIndexSource(ProviderIndexUtil::tryGetIndexDir(True));
if (published && published.sha256 != ProviderIndexUtil::getIndexSha256()) {
    ProviderIndexUtil::reloadIndex();
}
        @endcode

        @see reloadIndex()

        @since ProviderIndexUtil 1.2
    */
    static *string getIndexSha256() {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        return index_sha256;
    }

    #! Returns the apps of an index with the digests of their metadata
    /** @param manifest the metadata cache manifest of the index, if it has been read
        @param canonical_apps the apps of an index read from its canonical index file
        @param appmap the routing app map of the index

        @return the apps of the index with the digests of their metadata, which is @ref nothing for an app whose
        metadata has no known digest; if neither the manifest nor the apps of a canonical index file are known, the
        apps are those of the routing app map
    */
    static private:internal hash<string, *string> getIndexAppDigests(*hash<DataProviderMetadataCacheManifest> manifest,
            *hash<string, bool> canonical_apps, *hash<string, hash<string, bool>> appmap) {
        if (manifest) {
            return (map {$1.key: $1.value.sha256}, manifest.apps.pairIterator()) ?? {};
        }
        return (map {$1: NOTHING}, keys (canonical_apps ?? appmap)) ?? {};
    }

    # process-wide registry getter (qore#8245)
    #! Returns a list of cached app info
    static *list<hash<auto>> getCachedApps() {
        return getAllAppInfo().values();
    }

    # process-wide registry getter (qore#8245)
    #! Searches the app info cache for applications whose names or descriptions match a regular expression pattern
    /** @param regex_pattern A regular expression pattern to match in the \c name and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All cached applications that match the regular expression pattern in the \c name or \c desc fields
    */
    static *list<hash<auto>> searchCachedAppRegex(string regex_pattern, int regex_options = RE_Caseless) {
        return map $1, getAllAppInfo().values(),
            regex($1.name, regex_pattern, regex_options) || regex($1.desc, regex_pattern, regex_options);
    }

    # process-wide registry getter (qore#8245)
    #! Searches for cachde applications whose names or descriptions match a substring
    /** @param substr A substring to match in the \c name and \c desc fields; pending apps only are matched with the
        name
        @param ignore_case Ignore case when searching

        @return All cached applications that match the substring argument in the \c name or \c desc fields
    */
    static *list<hash<auto>> searchCachedAppSubstr(string substr, bool ignore_case = True) {
        *hash<string, hash<auto>> apps = getAllAppInfo();
        if (ignore_case) {
            substr = substr.upr();

            return map $1, apps.values(),
                ($1.name.upr().find(substr) >= 0) || ($1.desc.upr().find(substr) >= 0);
        }
        return map $1, apps.values(), ($1.name.find(substr) >= 0) || ($1.desc.find(substr) >= 0);
    }

    # process-wide registry getter (qore#8245)
    #! Try to return any cached app info for the given app
    static *hash<auto> tryGetAppInfo(string app) {
        return getConsistent(sub () { checkAppMetadata(app); }, auto sub () { return index.appinfomap{app}; });
    }

    #! Returns the info of all cached apps
    static private:internal *hash<string, hash<auto>> getAllAppInfo() {
        return getConsistent(\ProviderIndexUtil::checkAllAppMetadata(), auto sub () { return index.appinfomap; });
    }

    #! Returns the cached actions of the given app
    static private:internal *hash<string, hash<auto>> getAppActions(string app) {
        return getConsistent(sub () { checkActionMetadata(app); },
            auto sub () { return index.actioninfomap{app}; });
    }

    #! Returns all cached actions, keyed by \c "<app>/<action>"
    static private:internal *hash<string, hash<auto>> getAllActions() {
        return getConsistent(\ProviderIndexUtil::checkAllActionMetadata(),
            auto sub () { return index.top_actioninfomap; });
    }

    #! Makes sure that metadata is in the cache, and returns it from the same index state
    /** @param check makes sure that the metadata is in the cache
        @param get returns the metadata; called with the lock held

        @return the value returned by @a get

        If the index is reloaded after @a check was called, it is called again for the reloaded index, so the
        metadata of two indexes is never mixed
    */
    static private:internal auto getConsistent(code<nothing()> check, code<auto()> get) {
        while (True) {
            int gen = index_generation;
            check();
            m.lock();
            on_exit m.unlock();
            if (gen == index_generation) {
                return get();
            }
        }
    }

    # process-wide registry getter (qore#8245)
    #! Returns the indexed actions of the given app
    /** Reading indexed actions never loads the provider modules that implement them: option types are described by
        plain data in each option's \c type_info, the types in the data provider info are described by plain data
        too (\c DataProvider::IndexedDataProviderInfo), and output types are not indexed, so an indexed action has
        no objects and can be serialized.

        @param app the app name

        @return the app's indexed actions as \c DataProvider::DataProviderIndexedActionInfo hashes; @ref nothing if
        the app has no indexed actions

        @par Example:
        @code{.py}
*list<hash<auto>> actions = ProviderIndexUtil::tryGetActionMetadataForApp("OpenSearch");
        @endcode

        @note An action whose metadata cannot be read is logged and omitted

        @note A type object can be created from an option's \c type_info with
        \c DataProvider::AbstractDataProviderType::get(), and the data provider info with type objects with
        \c DataProvider::DataProvider::restoreIndexedInfo(); a restored type has the described structure and
        constraints but not any custom behavior of the original type's class.  The exact types are available from
        the registered action with \c DataProvider::DataProviderActionCatalog::getAppAction(), which loads the app's
        modules.

        @see tryGetActionMetadata()

        @since ProviderIndexUtil 1.2
    */
    static *list<hash<auto>> tryGetActionMetadataForApp(string app) {
        *hash<string, hash<auto>> actions = getAppActions(app);
        return actions ? actions.values() : NOTHING;
    }

    #! Returns registered actions in the form of the actions of the index
    /** This is the form that @ref tryGetActionMetadataForApp() gives an indexed action in: option types are
        described by plain data, the data provider info is a \c DataProvider::IndexedDataProviderInfo hash, and
        dynamic callbacks and output types are left out, so the result can be serialized, for example with JSON or
        YAML, also when no index is used.  As when the index is created, dynamic type and default value callbacks
        are not run (see \c DataProvider::DataProviderStaticMetadataHelper).

        The result has the content of @ref tryGetActionMetadataForApp() for the same actions with two differences
        of form: a member that a type description does not have is left out, where the index gives it with no
        value, and the \c unique_key of a type description is the key of the type in this process, where the index
        gives a key of its own type table that does not depend on the process.

        @param actions registered actions as \c DataProvider::DataProviderActionInfo hashes, for example from
        \c DataProvider::DataProviderActionCatalog::getActions()
        @param tables if @ref True, each type with fields and each union type that a type description refers to is
        described once in the \c type_graph table of the description, and the description refers to it by its key in
        \c type_ref, as the option types of indexed actions are described; otherwise a type is described again at every
        place that refers to it.  Code that reads descriptions with tables must restore them: the option types with
        \c DataProvider::AbstractDataProviderType::get(), and the data provider info with
        \c DataProvider::DataProvider::restoreIndexedInfo()

        @return the actions as \c DataProvider::DataProviderIndexedActionInfo hashes, in the order given

        @par Example:
        @code{.py}
%requires DataProvider
list<hash<auto>> actions = ProviderIndexUtil::getIndexedActionInfo(DataProviderActionCatalog::getActions("Csv"));
        @endcode

        @throw PERMISSION-DENIED the calling code is restricted from loading modules or from reflection, which the
        conversion uses
        @throw DATA-TYPE-GRAPH-ERROR \a tables is @ref True and a type graph is already being described in this thread

        @since ProviderIndexUtil 1.6
        @since ProviderIndexUtil 1.12 added the \a tables argument
    */
    static list<hash<auto>> getIndexedActionInfo(*list<hash<auto>> actions, *bool tables) {
        if (SandboxManager::isCallerRestricted(DOM_MODULE | DOM_REFLECTION)) {
            throw "PERMISSION-DENIED", "the calling code may not convert actions to their indexed form, as it is "
                "restricted from loading modules or from reflection";
        }
        if (!actions) {
            return ();
        }
        hash<MetadataDeserializeContext> ctx = createMetadataDeserializeContext();
        if (tables) {
            # one builder for the option types of all actions, so that a type of several options is described once
            ctx.type_builder = Class::forName("DataProvider::DataTypeGraphBuilder").newObject();
        }
        # the result is static metadata, as in the index: dynamic type and default value callbacks must not run
        # (DataProvider::DataProviderStaticMetadataHelper, which cannot be required here: see
        # createMetadataDeserializeContext())
        object static_metadata = Class::forName("DataProvider::DataProviderStaticMetadataHelper").newObject();
        on_exit delete static_metadata;
        return map getIndexedAction($1, ctx), actions;
    }

    #! Returns the actions of the given app that declare an alternative to its scheme connection
    /** An action declares an alternative with a \c connection_alternative key in its metadata; the declaration
        itself is not validated here.  The declarations are recorded in the routing index, so no app's metadata is
        read and no provider module is loaded.

        @param app the app name

        @return a hash of the declaring actions' names, each with the value @ref True, which is empty if the app
        declares none or is not indexed; @ref nothing if the index does not record the declarations, because it
        was published by an earlier version of this module, in which case they can only be found by reading the
        app's metadata; see @ref hasConnectionAlternatives()

        @par Example:
        @code{.py}
*hash<string, bool> actions = ProviderIndexUtil::tryGetConnectionAlternativeActions("Discord");
if (!exists actions) {
    # the index predates the declarations: read the app's metadata instead
}
        @endcode

        @since ProviderIndexUtil 1.2
    */
    static *hash<string, bool> tryGetConnectionAlternativeActions(string app) {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        if (!exists index.altmap) {
            return NOTHING;
        }
        return index.altmap{app} ?? {};
    }

    #! Returns @ref True if the index records which actions declare an alternative to their app's scheme connection
    /** @return @ref True if @ref tryGetConnectionAlternativeActions() answers from the index; @ref False if the
        index was published by an earlier version of this module that does not record the declarations

        @since ProviderIndexUtil 1.2
    */
    static bool hasConnectionAlternatives() {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        return exists index.altmap;
    }

    #! Returns the names of the data provider factories in the index
    /** The names are read from the routing index, so no factory info is read and no provider module is loaded.

        @return the sorted names of the factories that the index maps to a module; @ref nothing if no index is
        published or the process is in index build mode

        @note A factory is only in the index if it was known when the index was built; a factory in the index is
        not necessarily registered in the current process, since its module is loaded on demand

        @see tryGetIndexedFactoryInfo()

        @since ProviderIndexUtil 1.2
    */
    static *list<string> getIndexedFactories() {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        return index.factorymap ? sort(keys index.factorymap) : NOTHING;
    }

    #! Returns the info of the given data provider factory from the index
    /** The info is read from the metadata cache, or from the canonical index file of an index published without
        MessagePack support (see @ref hasMessagePack()), when the info of any factory is first requested, and then kept
        in memory; no provider module is loaded.

        @param factory the factory name

        @return the factory info as returned by \c DataProvider::AbstractDataProviderFactory::getInfoAsData() with
        type information; @ref nothing if the factory has no info in the index, or if the index does not record
        factory info, because it was published by an earlier version of this module, in which case the factory's
        module must be loaded to get its info; see @ref hasIndexedFactoryInfo()

        @par Example:
        @code{.py}
%requires DataProvider
*hash<auto> info = ProviderIndexUtil::tryGetIndexedFactoryInfo("swagger");
if (!info && !ProviderIndexUtil::hasIndexedFactoryInfo()) {
    # the index predates factory info: load the factory instead
    info = DataProvider::getFactoryEx("swagger").getInfoAsData(True);
}
        @endcode

        @note \c DataProvider::DataProvider::tryGetFactoryInfoAsData() returns the info of a factory from the
        registered factory, from the index, or by loading the factory's module, in that order

        @since ProviderIndexUtil 1.2
    */
    static *hash<auto> tryGetIndexedFactoryInfo(string factory) {
        return getFactoryInfoMap(){factory};
    }

    #! Returns the info of all data provider factories with info in the index
    /** @return the info of each factory with info in the index, keyed by factory name, as returned by
        \c DataProvider::AbstractDataProviderFactory::getInfoAsData() with type information; @ref nothing if the
        index does not record factory info; see @ref hasIndexedFactoryInfo()

        @par Example:
        @code{.py}
*hash<string, hash<auto>> factories = ProviderIndexUtil::getIndexedFactoryInfoMap();
        @endcode

        @since ProviderIndexUtil 1.2
    */
    static *hash<string, hash<auto>> getIndexedFactoryInfoMap() {
        return getFactoryInfoMap();
    }

    #! Returns @ref True if the index records the info of its data provider factories
    /** @return @ref True if @ref tryGetIndexedFactoryInfo() answers from the index; @ref False if no index is
        published, the process is in index build mode, or the index was published by an earlier version of this
        module, or its factory info cannot be read, in which case the error is reported by
        @ref getIndexReadError()

        @since ProviderIndexUtil 1.2
    */
    static bool hasIndexedFactoryInfo() {
        return exists getFactoryInfoMap();
    }

    #! Returns the factory info of the index, reading it on first use
    static private:internal *hash<string, hash<auto>> getFactoryInfoMap() {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        if (!factory_info_checked) {
            int failures = read_failures;
            # an index read from its canonical index file has its factory info already; an index read from its
            # routing index, which only then has a digest, has it in its metadata cache or, if it was published
            # without one, in its canonical index file
            if (index_sha256 && !exists index.factoryinfomap) {
                index.factoryinfomap = readProcessFactoryInfo();
            }
            factory_info_checked = keepsRead(!exists index.factoryinfomap && read_failures != failures);
        }
        return index.factoryinfomap;
    }

    #! Reads the factory info of the process's index, read from its routing index; must be called with the lock held
    /** The info is read from the metadata cache; if the index was published without one, as when MessagePack support
        was not available, it is read from the canonical index file.

        @return the factory info, or @ref nothing if the index does not record it; if it cannot be read from the
        metadata cache, it is read from any canonical index file, and the error is reported by
        @ref getIndexReadError()
    */
    static private:internal *hash<string, hash<auto>> readProcessFactoryInfo() {
        *hash<DataProviderMetadataCacheManifest> manifest = readMetadataCacheManifest();
        if (manifest) {
            if (!manifest.factories) {
                return;
            }
            # an index that records factory info can have none, which is not the same as not recording it
            *hash<string, hash<auto>> rv = readFactoryInfoChunk(manifest.factories, manifest.version);
            if (exists rv) {
                return rv;
            }
        }
        # there is no metadata cache, or it cannot be read; a canonical index file published with the index holds the
        # same info
        return readCanonicalDataProviderIndex().factoryinfomap;
    }

    #! Returns the apps and actions that could not be initialized when the index was built
    /** An index is built even if some apps or actions cannot be initialized, for example because a resource that
        an app needs is not available; each such failure is recorded in the index, and the app or action is
        unavailable in it, while the other apps and actions are indexed normally.  The failures are read from the
        metadata cache when they are first requested, and then kept in memory; no provider module is loaded.

        @param app the app whose failures are returned; if not given, the failures of every app are returned

        @return the failures, the failures of each app in app name order, the app's own failures first, then those
        of its actions in action name order; empty if there are none; @ref nothing if the index does not record
        failures, because it was published by an earlier version of this module, or its failures cannot be read, in
        which case the error is reported by @ref getIndexReadError(); see @ref hasIndexedFailureInfo()

        @par Example:
        @code{.py}
foreach *hash<ProviderIndexFailureInfo> failure in (ProviderIndexUtil::getIndexedFailures()) {
    printf("%s%s is unavailable: %s: %s\n", failure.app, failure.action ? "/" + failure.action : "",
        failure.error, failure.description);
}
        @endcode

        @see
        - tryGetAppFailure()
        - tryGetActionFailure()

        @since ProviderIndexUtil 1.2
    */
    static *list<hash<ProviderIndexFailureInfo>> getIndexedFailures(*string app) {
        *hash<string, list<hash<auto>>> failuremap = getFailureMap();
        if (!exists failuremap) {
            return NOTHING;
        }
        list<hash<ProviderIndexFailureInfo>> rv = ();
        foreach string failed_app in (exists app ? (app,) : sort(keys failuremap)) {
            map rv += cast<hash<ProviderIndexFailureInfo>>($1), failuremap{failed_app};
        }
        return rv;
    }

    #! Returns the failure that made the given app unavailable when the index was built, if any
    /** @param app the app name

        @return the app's own failure; @ref nothing if the app did not fail, if only some of its actions failed
        (see @ref tryGetActionFailure()), or if the index does not record failures; see @ref getIndexedFailures()

        @par Example:
        @code{.py}
if (*hash<ProviderIndexFailureInfo> failure = ProviderIndexUtil::tryGetAppFailure("Trello")) {
    throw "APP-UNAVAILABLE", sprintf("%s: %s", failure.error, failure.description);
}
        @endcode

        @since ProviderIndexUtil 1.2
    */
    static *hash<ProviderIndexFailureInfo> tryGetAppFailure(string app) {
        foreach hash<auto> failure in (getFailureMap(){app}) {
            if (!exists failure.action) {
                return cast<hash<ProviderIndexFailureInfo>>(failure);
            }
        }
    }

    #! Returns the failure that made the given action unavailable when the index was built, if any
    /** @param app the app name
        @param action the action name

        @return the action's failure, or, if the action has none, the failure of its app, which makes all of its
        actions unavailable; @ref nothing if neither failed, or if the index does not record failures; see
        @ref getIndexedFailures()

        @par Example:
        @code{.py}
*hash<ProviderIndexFailureInfo> failure = ProviderIndexUtil::tryGetActionFailure("Trello", "create-card");
        @endcode

        @since ProviderIndexUtil 1.2
    */
    static *hash<ProviderIndexFailureInfo> tryGetActionFailure(string app, string action) {
        *hash<auto> app_failure;
        foreach hash<auto> failure in (getFailureMap(){app}) {
            if (failure.action === action) {
                return cast<hash<ProviderIndexFailureInfo>>(failure);
            }
            if (!exists failure.action && !app_failure) {
                app_failure = failure;
            }
        }
        return app_failure ? cast<hash<ProviderIndexFailureInfo>>(app_failure) : NOTHING;
    }

    #! Returns @ref True if the index records the apps and actions that could not be initialized when it was built
    /** @return @ref True if @ref getIndexedFailures() answers from the index; @ref False if no index is published,
        the process is in index build mode, the index was published by an earlier version of this module or read
        from its canonical index file, or its failures cannot be read, in which case the error is reported by
        @ref getIndexReadError()

        @since ProviderIndexUtil 1.2
    */
    static bool hasIndexedFailureInfo() {
        return exists getFailureMap();
    }

    #! Returns the failures recorded by the index, reading them on first use
    static private:internal *hash<string, list<hash<auto>>> getFailureMap() {
        checkDataIndex();
        m.lock();
        on_exit m.unlock();
        if (!failure_info_checked) {
            int failures = read_failures;
            # the failures are only recorded in the metadata cache; the canonical index file does not hold them
            if (metadata_cache_sha256 && !exists index.failuremap) {
                index.failuremap = readProcessFailureInfo();
            }
            failure_info_checked = keepsRead(!exists index.failuremap && read_failures != failures);
        }
        return index.failuremap;
    }

    #! Reads the failures recorded by the process's index from its metadata cache; must be called with the lock held
    /** @return the failures, or @ref nothing if the index does not record them, or if they cannot be read, in which
        case the error is reported by @ref getIndexReadError()
    */
    static private:internal *hash<string, list<hash<auto>>> readProcessFailureInfo() {
        *hash<DataProviderMetadataCacheManifest> manifest = readMetadataCacheManifest();
        if (!manifest.failures) {
            return;
        }
        return readFailureInfoChunk(manifest.failures, manifest.version);
    }

    #! Returns @ref True if the given action declares an alternative to its app's scheme connection
    /** @param action an action in serialized, indexed, or registered form
    */
    static private:internal bool declaresConnectionAlternative(*hash<auto> action) {
        return exists action.metadata.connection_alternative;
    }

    #! Returns the app to action map of the actions declaring an alternative to their app's scheme connection
    /** @param actioninfomap the app to action map of all actions
    */
    static private:internal hash<string, hash<string, bool>> getConnectionAlternativeMap(*hash<auto> actioninfomap) {
        hash<string, hash<string, bool>> rv = {};
        foreach hash<auto> app in (actioninfomap.pairIterator()) {
            foreach hash<auto> action in (app.value.pairIterator()) {
                if (declaresConnectionAlternative(action.value)) {
                    rv{app.key}{action.key} = True;
                }
            }
        }
        return rv;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the given indexed action
    /** Only this action is restored: the other actions of its app are not, and of the type descriptions of the app,
        only those that the action refers to are restored.  Descriptions shared with the app's other actions are
        restored once, when they are first needed.

        @param app the app name
        @param action the action name

        @return the action as a \c DataProvider::DataProviderIndexedActionInfo hash; @ref nothing if the action is
        not indexed, or if its metadata cannot be read, in which case the error is logged once

        @par Example:
        @code{.py}
*hash<auto> action = ProviderIndexUtil::tryGetActionMetadata("OpenSearch", "search-index");
        @endcode

        @see
        - tryGetActionMetadataForApp() for how option types are described
        - tryGetActionSummary() for the action-level fields of an action, which restores no type

        @since ProviderIndexUtil 1.2
    */
    static *hash<auto> tryGetActionMetadata(string app, string action) {
        return getConsistent(sub () { checkSingleActionMetadata(app, action); },
            auto sub () { return index.actioninfomap{app}{action}; });
    }

    #! Returns the action summaries of the given app
    /** An action summary holds the action-level fields of an indexed action (its names, descriptions, codes, groups,
        metadata, and path variables), the names of its options, and whether its data provider info declares
        expressions, but not its options or data provider info, so no type description is read or restored: the
        summaries of every app are read from one file of the index when they are first needed, and the metadata of
        the apps is not read.  Actions can be listed and selected with their summaries, and only the selected actions
        restored with @ref tryGetActionMetadata().

        Actions added to the cache with @ref addActionToCache() replace or add to the indexed actions, and the actions
        of apps removed with @ref removeCachedApp() are not returned, as for the other action lookups.

        @param app the app name

        @return the app's action summaries as \c DataProvider::DataProviderIndexedActionSummaryInfo hashes, in index
        order; @ref nothing if the app has no indexed or cached actions

        @par Example:
        @code{.py}
%requires DataProvider
# restore only the actions that send messages
list<hash<auto>> actions = ();
foreach auto summary in (ProviderIndexUtil::tryGetActionSummariesForApp("Slack") ?? ()) {
    if (summary.action_code == DPAT_SEND_MESSAGE) {
        *hash<auto> action = ProviderIndexUtil::tryGetActionMetadata(summary.app, summary.action);
        if (action) {
            actions += action;
        }
    }
}
        @endcode

        @note An index published before action summaries were recorded (ProviderIndexUtil 1.2 metadata cache
        versions 4 to 7) has its summaries read from the metadata of each of its apps, still without restoring any
        type; this is logged once, since recreating the index makes it faster

        @note An action whose metadata cannot be restored can have a summary; @ref tryGetActionMetadata() then
        returns @ref nothing for it

        @see
        - tryGetActionSummary()
        - getAllActionSummaries()
        - selectActionSummaries()

        @since ProviderIndexUtil 1.2
    */
    static *list<hash<auto>> tryGetActionSummariesForApp(string app) {
        *hash<string, hash<auto>> actions = getActionSummaries(app){app};
        return actions ? actions.values() : NOTHING;
    }

    #! Returns the action summary of the given action
    /** @param app the app name
        @param action the action name

        @return the action summary as a \c DataProvider::DataProviderIndexedActionSummaryInfo hash; @ref nothing if
        the action is not indexed or cached

        @par Example:
        @code{.py}
*hash<auto> summary = ProviderIndexUtil::tryGetActionSummary("OpenSearch", "search-index");
        @endcode

        @see tryGetActionSummariesForApp() for what an action summary holds

        @since ProviderIndexUtil 1.2
    */
    static *hash<auto> tryGetActionSummary(string app, string action) {
        return getActionSummaries(app){app}{action};
    }

    #! Returns the action summaries of all apps
    /** @return the action summaries as \c DataProvider::DataProviderIndexedActionSummaryInfo hashes keyed by app,
        then by action, in index order; apps with no actions are not included

        @par Example:
        @code{.py}
int count = foldl $1 + $2, (map $1.size(), ProviderIndexUtil::getAllActionSummaries().iterator()) ?? 0;
        @endcode

        @see tryGetActionSummariesForApp() for what an action summary holds

        @since ProviderIndexUtil 1.2
    */
    static hash<string, hash<string, hash<auto>>> getAllActionSummaries() {
        return getActionSummaries();
    }

    #! Returns the action summaries selected by the given code
    /** @param selector called with each action summary; the summaries for which it returns @ref True are returned
        @param app if given, only the summaries of this app are passed to @a selector

        @return the selected action summaries as \c DataProvider::DataProviderIndexedActionSummaryInfo hashes, in
        index order

        @par Example:
        @code{.py}
# restore only the actions marked for alert delivery
list<hash<auto>> actions = map ProviderIndexUtil::tryGetActionMetadata($1.app, $1.action),
    ProviderIndexUtil::selectActionSummaries(bool sub (hash<auto> action) {
        return action.metadata.alert_delivery_capable ?? False;
    });
        @endcode

        @note an exception thrown by @a selector propagates

        @see tryGetActionSummariesForApp() for what an action summary holds

        @since ProviderIndexUtil 1.2
    */
    static list<hash<auto>> selectActionSummaries(code<bool(hash<auto>)> selector, *string app) {
        list<hash<auto>> rv = ();
        foreach hash<auto> app_actions in (getActionSummaries(app).iterator()) {
            foreach hash<auto> action in (app_actions.iterator()) {
                if (selector(action)) {
                    push rv, action;
                }
            }
        }
        return rv;
    }

    #! Returns the action summaries of all apps, or of the given app, keyed by app, then by action
    static private:internal hash<string, hash<string, hash<auto>>> getActionSummaries(*string app) {
        return getConsistent(\ProviderIndexUtil::checkActionSummaries(),
            auto sub () { return getActionSummariesIntern(app); });
    }

    #! Returns the action summaries of all apps, or of the given app, with the cache edits applied
    /** Must be called with the lock held
    */
    static private:internal hash<string, hash<string, hash<auto>>> getActionSummariesIntern(*string app) {
        hash<string, hash<string, hash<auto>>> rv = {};
        list<string> apps = exists app ? (app,) : keys (action_summaries + live_action_summaries);
        foreach string name in (apps) {
            hash<string, hash<auto>> actions = {};
            # a removed app's indexed actions stay hidden
            if (!removed_apps{name} && action_summaries{name}) {
                actions = action_summaries{name};
            }
            if (live_action_summaries{name}) {
                actions += live_action_summaries{name};
            }
            if (actions) {
                rv{name} = actions;
            }
        }
        return rv;
    }

    #! Returns the actions matching the given action summary code, restored, from one index state
    /** @param app if given, only the actions of this app are matched
        @param match called with each action summary

        @return the matching actions, restored; @ref nothing if there are no actions to match; an action whose metadata
        cannot be read is left out
    */
    static private:internal *list<hash<auto>> searchActions(*string app, code<bool(hash<auto>)> match) {
        while (True) {
            int gen = index_generation;
            hash<string, hash<string, hash<auto>>> summaries = getActionSummaries(app);
            if (!summaries) {
                return;
            }
            list<hash<auto>> rv = ();
            foreach hash<auto> app_actions in (summaries.iterator()) {
                foreach hash<auto> summary in (app_actions.iterator()) {
                    if (!match(summary)) {
                        continue;
                    }
                    if (*hash<auto> action = tryGetActionMetadata(summary.app, summary.action)) {
                        push rv, action;
                    }
                }
            }
            # the actions of two indexes are never mixed
            if (gen == index_generation) {
                return rv;
            }
        }
    }

    # process-wide registry getter (qore#8245)
    #! Searches for cached application actions whose descriptions match a regular expression pattern
    /** @param app The application to search for actions in
        @param regex_pattern A regular expression pattern to match in the \c short_desc and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All cached actions that match the regular expression pattern in the \c short_desc or \c desc fields, as
        \c DataProvider::DataProviderIndexedActionInfo hashes

        @note If the application is not cached, no results are returned
    */
    static *list<hash<auto>> searchCachedAppActionRegex(string app, string regex_pattern,
            int regex_options = RE_Caseless) {
        return searchActions(app, getRegexMatch(regex_pattern, regex_options));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for cached application actions whose descriptions match a substring
    /** @param app The application to search for actions in
        @param substr A substring to match in the \c short_desc and \c desc fields
        @param ignore_case Ignore case when searching

        @return All actions that match the substring argument in the \c short_desc or \c desc fields, as
        \c DataProvider::DataProviderIndexedActionInfo hashes

        @note If the application is not cached, no results are returned
    */
    static *list<hash<auto>> searchCachedAppActionSubstr(string app, string substr, bool ignore_case = True) {
        return searchActions(app, getSubstrMatch(substr, ignore_case));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for cached actions whose descriptions match a regular expression pattern
    /** @param regex_pattern A regular expression pattern to match in the \c short_desc and \c desc fields
        @param regex_options Regular expression options; a case-insensitive match is performed by default

        @return All cached actions that match the regular expression pattern in the \c short_desc or \c desc fields
    */
    static *list<hash<auto>> searchCachedActionRegex(string regex_pattern,
            int regex_options = RE_Caseless) {
        return searchActions(NOTHING, getRegexMatch(regex_pattern, regex_options));
    }

    # process-wide registry getter (qore#8245)
    #! Searches for cached actions whose descriptions match a substring
    /** @param substr A substring to match in the \c short_desc and \c desc fields
        @param ignore_case Ignore case when searching

        @return All cached actions that match the substring argument in the \c short_desc or \c desc fields
    */
    static *list<hash<auto>> searchCachedActionSubstr(string substr, bool ignore_case = True) {
        return searchActions(NOTHING, getSubstrMatch(substr, ignore_case));
    }

    #! Returns code that matches actions whose descriptions match the given regular expression
    static private:internal code<bool(hash<auto>)> getRegexMatch(string regex_pattern, int regex_options) {
        return bool sub (hash<auto> action) {
            return regex(action.short_desc ?? "", regex_pattern, regex_options)
                || regex(action.desc ?? "", regex_pattern, regex_options);
        };
    }

    #! Returns code that matches actions whose descriptions contain the given substring
    static private:internal code<bool(hash<auto>)> getSubstrMatch(string substr, bool ignore_case) {
        if (ignore_case) {
            substr = substr.upr();
            return bool sub (hash<auto> action) {
                return ((action.short_desc ?? "").upr().find(substr) >= 0)
                    || ((action.desc ?? "").upr().find(substr) >= 0);
            };
        }
        return bool sub (hash<auto> action) {
            return ((action.short_desc ?? "").find(substr) >= 0) || ((action.desc ?? "").find(substr) >= 0);
        };
    }

    # process-wide registry getter (qore#8245)
    #! Returns all cached actions
    /** @return all cached actions as \c DataProvider::DataProviderIndexedActionInfo hashes
    */
    static *list<hash<auto>> getAllCachedActions() {
        return getAllActions().values();
    }

    #! Adds the given app and actions to the cache
    /** @param app the app info

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        @note The app info replaces any indexed info of the app, and is kept when the index is reloaded with
        @ref reloadIndex()
    */
    static addAppToCache(hash<auto> app) [dom=PROCESS_CONTROL] {
        # the index and its configuration are process-wide (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::addAppToCache", "add an app to");
        if (!app.name) {
            throw "PROVIDER-INDEX-ERROR", sprintf("Cannot add app info to cache: app name is missing (%y)", app);
        }
        while (True) {
            int gen = index_generation;
            checkAppMetadata(app.name);
            m.lock();
            on_exit m.unlock();
            # the index was replaced after the app's metadata was checked
            if (gen != index_generation) {
                continue;
            }
            index.appinfomap{app.name} = app;
            remove raw_appinfomap{app.name};
            app_metadata_initialized{app.name} = True;
            live_appinfomap{app.name} = app;
            return;
        }
    }

    #! Adds the given action to the cache
    /** @param action a registered action as a \c DataProvider::DataProviderActionInfo hash; it is cached as a
        \c DataProvider::DataProviderIndexedActionInfo hash, like an indexed action

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        Option types that exceed the tree description limit share a type table for this action. Each such option
        gives the table in \c type_info.type_graph, so its type can be restored from its description alone.

        @note The action replaces any indexed action with the same name, and is kept when the index is reloaded with
        @ref reloadIndex()
    */
    static addActionToCache(hash<auto> action) [dom=PROCESS_CONTROL] {
        # the index and its configuration are process-wide (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::addActionToCache", "add an action to");
        if (!checkMetadataContext()) {
            throw "PROVIDER-INDEX-ERROR", sprintf("Cannot add action %y of app %y to the cache while the data "
                "provider index is initializing", action.action, action.app);
        }
        action = getIndexedAction(action, getMetadataContext(), False, describeCachedOptions(action.options));
        hash<auto> summary = castActionSummary(getSerializedActionSummary(action), getMetadataContext());
        while (True) {
            int gen = index_generation;
            checkAppMetadata(action.app);
            checkActionMetadata(action.app);
            m.lock();
            on_exit m.unlock();
            # the index was replaced after the app's metadata was checked
            if (gen != index_generation) {
                continue;
            }
            if (!index.appinfomap{action.app}) {
                throw "PROVIDER-INDEX-ERROR", sprintf("Cannot add action for unknown app %y to cache", action.app);
            }
            if (!action.action) {
                throw "PROVIDER-INDEX-ERROR", sprintf("Cannot add action info to cache for app %y: action name is "
                    "missing", action.app);
            }
            setCachedActionIntern(action);
            remove raw_actioninfomap{action.app}{action.action};
            action_metadata_initialized{action.app} = True;
            live_actioninfomap{action.app}{action.action} = action;
            live_action_summaries{action.app}{action.action} = summary;
            return;
        }
    }

    #! Removes the given app and all its actions from the cache
    /** @param app the app name

        @return @ref True if the app was in the cache and has been removed, @ref False if it was not in the cache

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        @note A removed app's indexed metadata stays hidden when the index is reloaded with @ref reloadIndex(); only
        info and actions added again with @ref addAppToCache() and @ref addActionToCache() are cached for it
    */
    static bool removeCachedApp(string app) [dom=PROCESS_CONTROL] {
        # the index and its configuration are process-wide (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::removeCachedApp", "remove an app from");
        while (True) {
            int gen = index_generation;
            # the app's actions are not restored: they are discarded
            checkAppMetadata(app);
            m.lock();
            on_exit m.unlock();
            # actions of the app being restored in another thread would be added after they are removed
            while (exists action_metadata_initializing{app} && action_metadata_initializing{app} != gettid()) {
                metadata_init_cond.wait(m);
            }
            # the index was replaced after the app's metadata was checked
            if (gen != index_generation) {
                continue;
            }
            if (!remove index.appinfomap{app}) {
                return False;
            }
            map remove index.top_actioninfomap{app + "/" + $1}, keys (remove index.actioninfomap{app});
            remove raw_actioninfomap{app};
            remove action_restored{app};
            # the app's indexed actions are never read again
            action_metadata_initialized{app} = True;
            remove index.altmap{app};
            remove live_appinfomap{app};
            remove live_actioninfomap{app};
            remove live_action_summaries{app};
            removed_apps{app} = True;
            return True;
        }
    }

    #! Try to ensure that any required module is loaded for the given factory
    /** @param factory the data provider factory name

        @return @ref True if the module was loaded, @ref False if it was not (always @ref False for sandbox-governed
        callers, which cannot load factory modules on demand; see qore#9062)
    */
    static bool checkFactoryModule(string factory) {
        if (SandboxManager::isSandboxed()) {
            return False;
        }
        checkDataIndex();

        if (exists (*string mod = index.factorymap{factory})) {
            return ProviderIndexUtil::loadIndexModule(mod);
        }
        return False;
    }

    #! Try to ensure that any required modules are loaded for the given data provider application
    /** @param app the data provider application

        @return @ref True if at least one required module was loaded, @ref False if none was (always @ref False for
        sandbox-governed callers, which cannot load application modules on demand; see qore#9062)
    */
    static bool checkAppModule(string app) {
        if (SandboxManager::isSandboxed()) {
            return False;
        }
        checkDataIndex();

        if (*hash<string, bool> h = index.appmap{app}) {
            bool loaded = False;
            foreach string mod in (keys h) {
                if (ProviderIndexUtil::loadIndexModule(mod) && !loaded) {
                    loaded = True;
                }
            }
            return loaded;
        }
        return False;
    }

    #! Try to ensure that any required modules are loaded for the given connection scheme
    /** @param scheme the scheme

        @return @ref True if at least one required module was loaded, @ref False if none was (always @ref False for
        sandbox-governed callers, which cannot load connection scheme modules on demand; see qore#9062)
    */
    static bool checkSchemeModule(string scheme) {
        if (SandboxManager::isSandboxed()) {
            return False;
        }
        checkDataIndex();

        if (*hash<string, bool> h = index.schememap{scheme}) {
            bool loaded = False;
            foreach string mod in (keys h) {
                if (ProviderIndexUtil::loadIndexModule(mod) && !loaded) {
                    loaded = True;
                }
            }
            return loaded;
        }
        return False;
    }

    #! Tries to load the given module or path to the module
    /** @param mod the module to load

        @return @ref True if the module was loaded, @ref False if it was not

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is governed by a sandbox: sandboxed code cannot load
        modules through this module, also when its sandbox or its parse options (\c PO_NO_MODULES) do not let it load
        them itself (qore#9062)
    */
    static bool tryLoadModule(string mod) [dom=PROCESS_CONTROL,FILESYSTEM] {
        if (SandboxManager::isSandboxed()) {
            throw "PROVIDER-INDEX-REGISTRATION-DENIED", sprintf("sandboxed code cannot load module %y with "
                "ProviderIndexUtil::tryLoadModule(); module loading is restricted to trusted host code", mod);
        }
        return ProviderIndexUtil::loadIndexModule(mod);
    }

    #! Loads a module that the data provider index names, for a lookup that the module's caller makes
    /** Does not declare the \c PROCESS_CONTROL domain as tryLoadModule() does, which loads any module or path that it
        is given: a lookup (DataProvider::getFactory(), an application or connection scheme lookup) loads only the
        modules that the index names for what is looked up, also for code that is restricted from the domain
        (qore#6337)
    */
    private:internal static bool loadIndexModule(string mod) {
        # check local cache first to avoid acquiring the global module lock
        if (loaded_module_cache{mod}) {
            return True;
        }
        try {
            load_module(mod);
            loaded_module_cache{mod} = True;
            return True;
        } catch (hash<ExceptionInfo> ex) {
            addDiagnostic(ProviderIndexDiagnosticReason::ModuleLoadFailed, mod);
            logDiagnostic(LoggerLevel::LevelError, "Error loading module %y: %s: %s", mod, ex.err, ex.desc);
            return False;
        }
    }

    #! Returns a list of all app modules that have not been returned by a call to this method yet and are not loaded
    /** This reserves the pending modules for the caller: a later call returns nothing, so only the host's code may
        claim them (see @ref providerindexutil_published_index). Callers restricted from process control cannot call
        it. Individual app lookups load their indexed dependencies on demand.

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index
    */
    static *list<string> getAllAppModulesToLoad() [dom=PROCESS_CONTROL] {
        # the claim hides the pending modules from the host's later call (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::getAllAppModulesToLoad",
            "claim the pending app modules of");
        if (apps_loaded) {
            return;
        }
        checkDataIndex();
        if (!initialized) {
            return;
        }

        m.lock();
        on_exit m.unlock();

        # check again in the lock
        if (apps_loaded) {
            return;
        }

        # iterate all apps and calculate the set of unloaded modules
        hash<string, bool> loaded;
        foreach hash<auto> mod in (get_module_hash().values()) {
            loaded{mod.name} = True;
            if (mod.path.val()) {
                loaded{mod.path} = True;
            }
            if (mod.filename.val()) {
                loaded{mod.filename} = True;
            }
        }
        hash<string, bool> rv;
        foreach hash<string, bool> h in (index.appmap.iterator()) {
            foreach string dependency in (keys h) {
                if (!loaded{dependency}) {
                    rv{dependency} = True;
                }
            }
        }
        apps_loaded = True;

        return keys rv;
    }

    #! Checks if the data provider index has been populated
    static private:internal checkDataIndex() {
        if (initialized) {
            return;
        }

        # released when this method ends, also when the caller's sandbox ends its work
        *IndexReadClaim claim;
        while (!claim) {
            {
                AutoLock al(m);
                while (initializing && initializing_tid != gettid()) {
                    init_cond.wait(m);
                }

                # check again in the lock
                if (initialized) {
                    return;
                }

                if (initializing) {
                    # Re-entrant lookups can happen while readDataProviderIndex() loads modules or resolves typed hash
                    # fields.  Do not recursively initialize the index or try to relock this mutex from the same thread.
                    return;
                }
            }
            # nothing if another thread was first
            claim = runSharedBuild("claim-index");
        }

        # the mode does not change while the index is read
        bool build = build_mode;
        # a process building the index never reads the index it replaces
        hash<IndexStateInfo> state = build ? getEmptyIndexState() : readIndexState(False);

        {
            AutoLock al(m);
            # an index that code that a sandbox governs could not read is not kept for the process: its sandbox may have
            # refused it the files, as when the module has no capability to read them for it (see
            # initIndexFileReader()); the next reader reads the index again
            if (!build && index_read_error && !keepsRead(True)) {
                return;
            }
        }
        runSharedBuild("install-index", {"state": state});
    }

    #! Loads serialized metadata after routing-only initialization
    /** @param app an optional app name; when present, only that app's cache chunk is loaded
        @param actions if @ref False and no app is given, only the info of every app is loaded; the actions of each
        app remain deferred until they are needed, since the actions of all apps take many times the memory of
        their app info
    */
    static private:internal checkRawMetadataIndex(*string app = NOTHING, bool actions = True) {
        int gen = index_generation;
        checkDataIndex();
        if (!initialized || !raw_metadata_deferred || (app && raw_metadata_app_loaded{app})
                || (!app && !actions && raw_metadata_apps_loaded)) {
            return;
        }

        # released when this method ends, also when the caller's sandbox ends its work
        *IndexReadClaim claim;
        while (!claim) {
            {
                AutoLock al(m);
                while (raw_metadata_loading && raw_metadata_loading_tid != gettid()) {
                    metadata_init_cond.wait(m);
                }
                # the index was replaced; the caller checks the replacement
                if (gen != index_generation) {
                    return;
                }
                if (!raw_metadata_deferred || (app && raw_metadata_app_loaded{app})
                        || (!app && !actions && raw_metadata_apps_loaded)) {
                    return;
                }
                if (raw_metadata_loading) {
                    return;
                }
            }
            # nothing if another thread was first
            claim = runSharedBuild("claim-metadata", {"generation": gen});
        }

        hash<RawMetadataIndexResult> result = readDeferredRawDataProviderIndex(app, actions);
        bool keep;
        {
            AutoLock al(m);
            # the metadata that could not be read is read again by the next reader
            keep = keepsRead(result.failed);
        }
        runSharedBuild("install-metadata", {"app": app, "result": result, "keep": keep});
    }

    #! Keeps the serialized metadata read by checkRawMetadataIndex()
    /** @param result the metadata read
        @param keep @ref True if it is all that there is to read (see keepsRead())
        @param app the app whose metadata was read, or @ref nothing for all apps
    */
    static private:internal installRawMetadata(hash<RawMetadataIndexResult> result, bool keep, *string app) {
        AutoLock al(m);
        if (result.index) {
            # an app that was already loaded on its own may since have been restored, updated, or removed, so a
            # later load must not bring back its serialized entries; neither is serialized metadata kept for an app
            # or actions that have already been restored
            raw_appinfomap += map {$1.key: $1.value}, result.index.appinfomap.pairIterator(),
                !raw_metadata_app_loaded{$1.key} && !app_metadata_initialized{$1.key};
            # top_actioninfomap is rebuilt from the typed action metadata when it is restored; serialized
            # entries from the file are never published
            raw_actioninfomap += map {$1.key: $1.value}, result.index.actioninfomap.pairIterator(),
                !raw_metadata_app_loaded{$1.key} && !action_metadata_initialized{$1.key};
        }
        if (!keep) {
            return;
        }
        if (result.complete) {
            raw_metadata_deferred = False;
        } else if (app) {
            raw_metadata_app_loaded{app} = True;
        } else {
            raw_metadata_apps_loaded = True;
        }
    }

    #! Returns @ref True if the serialized metadata of the given app has been read for the process, so that an app
    #! without any is known to have none; must be called with the lock held
    static private:internal bool rawMetadataSettled(string app) {
        return !raw_metadata_deferred || raw_metadata_app_loaded{app};
    }

    #! Ensures that the shared metadata deserialization context has been initialized
    static private:internal bool checkMetadataContext() {
        # without the capability, a context made for code that a sandbox governs belongs to that sandbox: it is made for
        # each use and not kept (see sharedOp())
        if (metadata_initialized || (!shared_build && SandboxManager::recordsCreationProvenance())) {
            return True;
        }
        restoreShared("context");
        # nothing if this thread is making it
        return metadata_initializing_tid != gettid();
    }

    #! Restores a part of the serialized metadata of the index, or waits while another thread does it
    /** The calling thread waits here and not in the operation: the operation defers cancellation and the limits of the
        caller's sandbox, and the other thread can take any time

        @param op the operation; see sharedOp()
        @param data the arguments of the operation
    */
    static private:internal restoreShared(string op, *hash<auto> data) {
        while (runSharedBuild(op, data)) {
            AutoLock al(m);
            while (isRestoring(op, data.app)) {
                metadata_init_cond.wait(m);
            }
        }
    }

    #! Returns @ref True if another thread performs an operation of restoreShared(); must be called with the lock held
    static private:internal bool isRestoring(string op, *string app) {
        *int tid;
        switch (op) {
            case "context":
                tid = metadata_initializing_tid;
                break;
            case "app":
                tid = app_metadata_initializing{app};
                break;
            case "actions":
            case "action":
                tid = action_metadata_initializing{app};
                break;
            case "all-apps":
                return app_metadata_initializing && !hasThread(app_metadata_initializing);
            case "all-actions":
                return action_metadata_initializing && !hasThread(action_metadata_initializing);
        }
        return exists tid && tid != gettid();
    }

    #! Creates the shared metadata deserialization context; see checkMetadataContext()
    /** @return @ref True if another thread is creating it
    */
    static private:internal *bool initMetadataContext() {
        IndexReadClaim claim(m, nothing sub () {
            metadata_initializing = False;
            remove metadata_initializing_tid;
            metadata_init_cond.broadcast();
        });
        int tid = gettid();
        {
            AutoLock al(m);
            if (isRestoring("context")) {
                return True;
            }
            # made by another thread in the meantime, or being made by this one
            if (metadata_initialized || metadata_initializing) {
                return;
            }

            claim.activate();
            metadata_initializing_tid = tid;
            metadata_initializing = True;
        }

        hash<MetadataDeserializeContext> new_context = createMetadataDeserializeContext();

        {
            AutoLock al(m);
            metadata_context = new_context;
            metadata_initialized = True;
        }
    }

    #! Ensures that app metadata for the given app has been deserialized
    static private:internal checkAppMetadata(string app) {
        int gen = index_generation;
        checkRawMetadataIndex(app);
        if (!initialized || app_metadata_initialized{app} || !checkMetadataContext()) {
            return;
        }
        restoreShared("app", {"generation": gen, "app": app});
    }

    #! Restores the metadata of an app; see checkAppMetadata()
    /** @return @ref True if another thread is restoring it
    */
    static private:internal *bool restoreAppMetadata(int gen, string app) {
        int tid = gettid();
        IndexReadClaim claim(m, nothing sub () {
            remove app_metadata_initializing{app};
            metadata_init_cond.broadcast();
        });
        hash<auto> raw_info;
        {
            AutoLock al(m);
            if (isRestoring("app", app)) {
                return True;
            }
            # the index was replaced after its raw metadata was loaded; the caller checks the replacement
            if (gen != index_generation) {
                return;
            }
            if (app_metadata_initialized{app} || exists app_metadata_initializing{app}) {
                return;
            }
            if (!exists raw_appinfomap{app}) {
                if (rawMetadataSettled(app)) {
                    app_metadata_initialized{app} = True;
                }
                return;
            }
            claim.activate();
            app_metadata_initializing{app} = tid;
            raw_info = raw_appinfomap{app};
        }

        *hash<auto> app_info;
        try {
            app_info = deserializeAppInfo(raw_info, getMetadataContext());
        } catch (hash<ExceptionInfo> ex) {
            # the next caller restores what this one could not
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            # serialized entries must not be returned in place of typed ones
            addDiagnostic(ProviderIndexDiagnosticReason::AppMetadataUnreadable, NOTHING, app);
            logDiagnostic(LoggerLevel::LevelError, "Omitting app %y from the data provider index metadata; it cannot "
                "be read: %s: %s", app, ex.err, ex.desc);
        }

        {
            AutoLock al(m);
            if (exists app_info) {
                index.appinfomap{app} = app_info;
            } else {
                remove index.appinfomap{app};
            }
            remove raw_appinfomap{app};
            app_metadata_initialized{app} = True;
        }
    }

    #! Ensures that action metadata for the given app has been deserialized
    static private:internal checkActionMetadata(string app) {
        int gen = index_generation;
        checkRawMetadataIndex(app);
        if (!initialized || action_metadata_initialized{app} || !checkMetadataContext()) {
            return;
        }
        restoreShared("actions", {"generation": gen, "app": app});
    }

    #! Restores the actions of an app; see checkActionMetadata()
    /** @return @ref True if another thread is restoring it
    */
    static private:internal *bool restoreActionMetadata(int gen, string app) {
        int tid = gettid();
        IndexReadClaim claim(m, nothing sub () {
            remove action_metadata_initializing{app};
            metadata_init_cond.broadcast();
        });
        hash<string, hash<auto>> raw_actions;
        # the actions restored on their own
        *hash<string, bool> restored;
        {
            AutoLock al(m);
            if (isRestoring("actions", app)) {
                return True;
            }
            # the index was replaced after its raw metadata was loaded; the caller checks the replacement
            if (gen != index_generation) {
                return;
            }
            if (action_metadata_initialized{app} || exists action_metadata_initializing{app}) {
                return;
            }
            if (!exists raw_actioninfomap{app}) {
                if (rawMetadataSettled(app)) {
                    action_metadata_initialized{app} = True;
                }
                return;
            }
            claim.activate();
            action_metadata_initializing{app} = tid;
            raw_actions = raw_actioninfomap{app};
            restored = action_restored{app};
        }

        hash<auto> action_map;
        try {
            action_map = deserializeActionsWithContext({app: getUnrestoredActions(raw_actions, restored)},
                getMetadataContext());
        } catch (hash<ExceptionInfo> ex) {
            # the next caller restores what this one could not
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            addDiagnostic(ProviderIndexDiagnosticReason::ActionsUnreadable, NOTHING, app);
            logDiagnostic(LoggerLevel::LevelError, "Ignoring error deserializing actions for app %y from the data provider "
                "index: %s", app, get_exception_string(ex));
        }

        {
            AutoLock al(m);
            mergeIndexedActions(app, getRestoredAppActions(app, raw_actions, action_map{app}));
            remove raw_actioninfomap{app};
            remove action_restored{app};
            action_metadata_initialized{app} = True;
        }
    }

    #! Returns the serialized actions of an app that have not been restored on their own
    /** @param raw_actions the app's serialized actions
        @param restored the app's actions restored on their own, or that could not be restored
    */
    static private:internal hash<string, hash<auto>> getUnrestoredActions(hash<string, hash<auto>> raw_actions,
            *hash<string, bool> restored) {
        if (!restored) {
            return raw_actions;
        }
        return (map {$1.key: $1.value}, raw_actions.pairIterator(), !restored{$1.key}) ?? {};
    }

    #! Returns the restored actions of an app in index order; must be called with the lock held
    /** @param app the app name
        @param raw_actions the app's serialized actions, in index order
        @param restored the actions just restored

        @return the actions just restored and those restored on their own before, in index order; an action that
        could not be restored is left out
    */
    static private:internal hash<auto> getRestoredAppActions(string app, hash<string, hash<auto>> raw_actions,
            *hash<auto> restored) {
        if (!action_restored{app}) {
            return restored ?? {};
        }
        hash<auto> rv = {};
        foreach string action in (keys raw_actions) {
            if (exists restored{action}) {
                rv{action} = restored{action};
            } else if (action_restored{app}{action} && exists index.actioninfomap{app}{action}) {
                rv{action} = index.actioninfomap{app}{action};
            }
        }
        return rv;
    }

    #! Ensures that the given indexed action has been restored, without restoring the other actions of its app
    /** Only the type descriptions that the action refers to are restored; the descriptions shared with other actions
        of the app are restored once, when first needed by any of them.  An action that cannot be restored is logged
        once and left out, as when all the actions of its app are restored.

        @param app the app name
        @param action the action name
    */
    static private:internal checkSingleActionMetadata(string app, string action) {
        int gen = index_generation;
        checkRawMetadataIndex(app);
        if (!initialized || action_metadata_initialized{app}
                || (gen == index_generation && action_restored{app}{action}) || !checkMetadataContext()) {
            return;
        }
        restoreShared("action", {"generation": gen, "app": app, "action": action});
    }

    #! Restores an action of an app; see checkSingleActionMetadata()
    /** @return @ref True if another thread is restoring it
    */
    static private:internal *bool restoreSingleActionMetadata(int gen, string app, string action) {
        int tid = gettid();
        IndexReadClaim claim(m, nothing sub () {
            remove action_metadata_initializing{app};
            metadata_init_cond.broadcast();
        });
        hash<auto> raw_action;
        {
            AutoLock al(m);
            if (isRestoring("action", app)) {
                return True;
            }
            # the index was replaced after its raw metadata was loaded; the caller checks the replacement
            if (gen != index_generation) {
                return;
            }
            if (action_metadata_initialized{app} || exists action_metadata_initializing{app}) {
                return;
            }
            if (!exists raw_actioninfomap{app}) {
                if (rawMetadataSettled(app)) {
                    action_metadata_initialized{app} = True;
                }
                return;
            }
            if (!exists raw_actioninfomap{app}{action} || action_restored{app}{action}) {
                return;
            }
            claim.activate();
            action_metadata_initializing{app} = tid;
            raw_action = raw_actioninfomap{app}{action};
        }

        *hash<auto> restored;
        try {
            restored = getIndexedAction(raw_action, getMetadataContext(), True);
        } catch (hash<ExceptionInfo> ex) {
            # the next caller restores what this one could not
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            addDiagnostic(ProviderIndexDiagnosticReason::ActionUnreadable, NOTHING, app, action);
            logDiagnostic(LoggerLevel::LevelError, "Omitting action %y of app %y from the data provider index metadata; it "
                "cannot be read: %s: %s", action, app, ex.err, ex.desc);
        }

        {
            AutoLock al(m);
            # an action added to the cache by the process wins over the indexed action with the same name
            if (restored && !exists index.actioninfomap{app}{action}) {
                index.actioninfomap{app}{action} = restored;
                index.top_actioninfomap{app + "/" + action} = restored;
            }
            action_restored{app}{action} = True;
        }
    }

    #! Ensures that all app metadata has been deserialized
    static private:internal checkAllAppMetadata() {
        int gen = index_generation;
        # the actions of each app are loaded only when needed
        checkRawMetadataIndex(NOTHING, False);
        if (!initialized || !raw_appinfomap || !checkMetadataContext()) {
            return;
        }
        restoreShared("all-apps", {"generation": gen});
    }

    #! Restores the metadata of all apps; see checkAllAppMetadata()
    /** @return @ref True if another thread is restoring it
    */
    static private:internal *bool restoreAllAppMetadata(int gen) {
        int tid = gettid();
        IndexReadClaim claim(m, nothing sub () {
            app_metadata_initializing = (map {$1.key: $1.value}, app_metadata_initializing.pairIterator(),
                $1.value != tid) ?? {};
            metadata_init_cond.broadcast();
        });
        hash<string, hash<auto>> raw_apps;
        list<string> apps;
        {
            AutoLock al(m);
            if (isRestoring("all-apps")) {
                return True;
            }
            # this thread is restoring some already
            if (app_metadata_initializing) {
                return;
            }
            # the index was replaced after its raw metadata was loaded; the caller checks the replacement
            if (gen != index_generation) {
                return;
            }
            apps = keys raw_appinfomap;
            if (!apps) {
                return;
            }
            claim.activate();
            map app_metadata_initializing{$1} = tid, apps.iterator();
            raw_apps = raw_appinfomap;
        }

        hash<string, hash<auto>> app_map = {};
        hash<MetadataDeserializeContext> ctx = getMetadataContext();
        foreach hash<auto> i in (raw_apps.pairIterator()) {
            try {
                app_map{i.key} = deserializeAppInfo(i.value, ctx);
            } catch (hash<ExceptionInfo> ex) {
                # the next caller restores what this one could not
                if (IndexStopErrors{ex.err}) {
                    rethrow;
                }
                # serialized entries must not be returned in place of typed ones
                addDiagnostic(ProviderIndexDiagnosticReason::AppMetadataUnreadable, NOTHING, i.key);
                logDiagnostic(LoggerLevel::LevelError, "Omitting app %y from the data provider index metadata; it "
                    "cannot be read: %s: %s", i.key, ex.err, ex.desc);
            }
        }

        {
            AutoLock al(m);
            index.appinfomap += app_map;
            raw_appinfomap = {};
            map app_metadata_initialized{$1} = True, apps.iterator();
        }
    }

    #! Ensures that all action metadata has been deserialized
    static private:internal checkAllActionMetadata() {
        int gen = index_generation;
        checkRawMetadataIndex();
        if (!initialized || !raw_actioninfomap || !checkMetadataContext()) {
            return;
        }
        restoreShared("all-actions", {"generation": gen});
    }

    #! Restores the actions of all apps; see checkAllActionMetadata()
    /** @return @ref True if another thread is restoring it
    */
    static private:internal *bool restoreAllActionMetadata(int gen) {
        int tid = gettid();
        IndexReadClaim claim(m, nothing sub () {
            action_metadata_initializing = (map {$1.key: $1.value}, action_metadata_initializing.pairIterator(),
                $1.value != tid) ?? {};
            metadata_init_cond.broadcast();
        });
        hash<string, hash<string, hash<auto>>> raw_actions;
        list<string> apps;
        # the actions restored on their own
        hash<string, hash<string, bool>> restored;
        {
            AutoLock al(m);
            if (isRestoring("all-actions")) {
                return True;
            }
            # this thread is restoring some already
            if (action_metadata_initializing) {
                return;
            }
            # the index was replaced after its raw metadata was loaded; the caller checks the replacement
            if (gen != index_generation) {
                return;
            }
            apps = select keys raw_actioninfomap, !action_metadata_initialized{$1};
            if (!apps) {
                return;
            }
            claim.activate();
            map action_metadata_initializing{$1} = tid, apps.iterator();
            raw_actions = map {$1: raw_actioninfomap{$1}}, apps.iterator();
            restored = action_restored;
        }

        hash<auto> action_map;
        try {
            action_map = deserializeActionsWithContext(
                (map {$1.key: getUnrestoredActions($1.value, restored{$1.key})}, raw_actions.pairIterator()),
                getMetadataContext());
        } catch (hash<ExceptionInfo> ex) {
            # the next caller restores what this one could not
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            addDiagnostic(ProviderIndexDiagnosticReason::ActionsUnreadable);
            logDiagnostic(LoggerLevel::LevelError, "Ignoring error deserializing actions from the data provider index: %s",
                get_exception_string(ex));
            action_map = map {$1: {}}, apps.iterator();
        }

        {
            AutoLock al(m);
            foreach string app in (apps) {
                mergeIndexedActions(app, getRestoredAppActions(app, raw_actions{app}, action_map{app}));
            }
            map remove raw_actioninfomap{$1}, apps.iterator();
            map remove action_restored{$1}, apps.iterator();
            map action_metadata_initialized{$1} = True, apps.iterator();
        }
    }

    #! Ensures that the action summaries of the index in use have been read
    /** The summaries are read from the action summary file of the metadata cache; an index that predates it has
        them read from the metadata of each of its apps, without restoring any type description, and an index
        without a metadata cache from the metadata in memory
    */
    static private:internal checkActionSummaries() {
        int gen = index_generation;
        checkDataIndex();
        if (!initialized || action_summaries_loaded || !checkMetadataContext()) {
            return;
        }

        bool from_cache;
        # released when the summaries have been read, also when the caller's sandbox ends its work
        *IndexReadClaim claim;
        while (True) {
            {
                AutoLock al(m);
                # the summaries are read like the other serialized metadata: by one thread, which a reload waits for
                while (raw_metadata_loading && raw_metadata_loading_tid != gettid()) {
                    metadata_init_cond.wait(m);
                }
                # the index was replaced; the caller checks the replacement
                if (gen != index_generation || action_summaries_loaded || raw_metadata_loading) {
                    return;
                }
                from_cache = exists metadata_cache_sha256;
            }
            # nothing if another thread was first
            if (!from_cache || (claim = runSharedBuild("claim-metadata", {"generation": gen}))) {
                break;
            }
        }

        *hash<string, hash<string, hash<auto>>> summaries;
        int failures = read_failures;
        if (from_cache) {
            summaries = readCachedActionSummaries();
            if (exists summaries) {
                AutoLock al(m);
                # summaries that could not all be read are read again by the next reader (see keepsRead())
                if (gen == index_generation) {
                    action_summaries = summaries;
                    action_summaries_loaded = keepsRead(read_failures != failures);
                }
                return;
            }
            # the serialized metadata is read below
            remove claim;
        }

        # there is no metadata cache, or its manifest cannot be read: the summaries are taken from the serialized
        # and restored actions in memory, which are read from the canonical index file, if there is one
        checkRawMetadataIndex();
        hash<string, hash<string, hash<auto>>> serialized = {};
        # the serialized metadata could not all be read
        bool raw_failed;
        {
            AutoLock al(m);
            if (gen != index_generation || action_summaries_loaded) {
                return;
            }
            raw_failed = raw_metadata_deferred;
            foreach hash<auto> app in (raw_actioninfomap.pairIterator()) {
                serialized{app.key} = map {$1.key: getSerializedActionSummary($1.value)}, app.value.pairIterator();
            }
            foreach hash<auto> app in (index.actioninfomap.pairIterator()) {
                serialized{app.key} = (serialized{app.key} ?? {})
                    + (map {$1.key: getSerializedActionSummary($1.value)}, app.value.pairIterator());
            }
        }
        summaries = runSharedBuild("summaries", serialized);

        AutoLock al(m);
        if (gen == index_generation && !action_summaries_loaded) {
            action_summaries = summaries;
            action_summaries_loaded = keepsRead(raw_failed);
        }
    }

    #! Reads the action summaries of the process's index from its metadata cache
    /** @return the action summaries, or @ref nothing if the manifest of the metadata cache cannot be read; if the
        action summary file cannot be read, the error is reported by @ref getIndexReadError(), and the summaries are
        read from the metadata of each app, as for an index that predates the file
    */
    static private:internal *hash<string, hash<string, hash<auto>>> readCachedActionSummaries() {
        *hash<DataProviderMetadataCacheManifest> manifest = readMetadataCacheManifest();
        if (!manifest) {
            return;
        }
        if (manifest.actions) {
            *string path;
            try {
                path = getMetadataCacheChunkPath("", manifest.actions.sha256, manifest.version);
                return runSharedBuild("summaries", readActionSummaryFile(path, manifest.actions));
            } catch (hash<ExceptionInfo> ex) {
                if (IndexStopErrors{ex.err}) {
                    rethrow;
                }
                setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("cannot read the action summaries of the data "
                    "provider index from %y: %s: %s", path ?? "<unknown>", ex.err, ex.desc));
            }
        } else {
            logDiagnostic(LoggerLevel::LevelInfo, "The data provider index was published before action summaries were "
                "recorded; they are read from the metadata of each app; recreate the index to list actions faster");
        }
        # the actions of each chunk are dropped as soon as their summaries are taken, and no type description is
        # restored
        hash<auto> serialized = {};
        foreach hash<auto> app in (manifest.apps.pairIterator()) {
            *hash<DataProviderIndexInfo> chunk = readMetadataCacheChunk(app.key, app.value, manifest.version);
            if (chunk.actioninfomap{app.key}) {
                serialized{app.key} = map {$1.key: getSerializedActionSummary($1.value)},
                    chunk.actioninfomap{app.key}.pairIterator();
            }
        }
        return runSharedBuild("summaries", serialized);
    }

    #! Reads and verifies an action summary file
    /** @param path the path of the file
        @param info the file's size and digest from the manifest

        @return the serialized action summaries, keyed by app, then by action

        @throw PROVIDER-INDEX-ERROR the file does not match its size or digest, or is not a hash of apps
    */
    static private:internal hash<auto> readActionSummaryFile(string path, hash<auto> info) {
        binary data = readIndexFileBinary(path);
        if (data.size() != info.size || digest("sha256", data).toHex() != info.sha256) {
            throw "PROVIDER-INDEX-ERROR", "the file does not match the size and digest recorded in the metadata "
                "cache manifest";
        }
        return unpackActionSummaryChunk(data);
    }

    #! Returns the serialized action summary of the given action
    /** @param action an action in the serialized form stored in the index, or an indexed action

        @return the action-level members of the action, with the \c option_names and \c has_expressions members
    */
    static private:internal hash<auto> getSerializedActionSummary(hash<auto> action) {
        # a typed hash cannot lose members
        hash<auto> rv = {} + action;
        rv -= ActionSummaryExcludedKeys;
        rv.option_names = action.options.typeCode() == NT_HASH ? keys action.options : ();
        rv.has_expressions = (action.data_provider_info.typeCode() == NT_HASH
            && action.data_provider_info.expressions) ? True : False;
        return rv;
    }

    #! Returns the given serialized action summaries as typed hashes
    /** @param serialized the serialized action summaries, keyed by app, then by action
        @param ctx the prepared deserialization context

        @return \c DataProvider::DataProviderIndexedActionSummaryInfo hashes keyed by app, then by action; a summary
        that cannot be read is logged and left out

        @throw PROVIDER-INDEX-ERROR the summaries of an app are not a hash
    */
    static private:internal hash<string, hash<string, hash<auto>>> castActionSummaries(hash<auto> serialized,
            hash<MetadataDeserializeContext> ctx) {
        hash<string, hash<string, hash<auto>>> rv = {};
        foreach hash<auto> app in (serialized.pairIterator()) {
            if (app.value.typeCode() != NT_HASH) {
                throw "PROVIDER-INDEX-ERROR", sprintf("the action summaries of app %y must be a hash; got %s "
                    "instead", app.key, app.value.type());
            }
            hash<string, hash<auto>> actions = {};
            foreach hash<auto> action in (app.value.pairIterator()) {
                try {
                    if (action.value.typeCode() != NT_HASH) {
                        throw "PROVIDER-INDEX-ERROR", sprintf("the action summary must be a hash; got %s instead",
                            action.value.type());
                    }
                    actions{action.key} = castActionSummary(action.value, ctx);
                } catch (hash<ExceptionInfo> ex) {
                    if (IndexStopErrors{ex.err}) {
                        rethrow;
                    }
                    addDiagnostic(ProviderIndexDiagnosticReason::ActionSummaryUnreadable, NOTHING, app.key, action.key);
                    logDiagnostic(LoggerLevel::LevelError, "Omitting the summary of action %y of app %y from the data provider "
                        "index; it cannot be read: %s: %s", action.key, app.key, ex.err, ex.desc);
                }
            }
            if (actions) {
                rv{app.key} = actions;
            }
        }
        return rv;
    }

    #! Returns the given serialized action summary as a DataProviderIndexedActionSummaryInfo hash
    static private:internal hash<auto> castActionSummary(hash<auto> summary, hash<MetadataDeserializeContext> ctx) {
        return ctx.action_summary_th.doCastWithOverrides(summary, {
            "path_vars": (summary.path_vars
                ? ctx.path_vars_th.doCastValues(summary.path_vars)
                : NOTHING),
        } + getReadOnlyOptionsOverride(summary, ctx) + getProcessingBillingOverrides(summary, ctx));
    }

    #! Returns the cast of read_only_options on a serialized action or action summary
    static private:internal hash<auto> getReadOnlyOptionsOverride(hash<auto> info,
            hash<MetadataDeserializeContext> ctx) {
        if (!exists info.read_only_options) {
            return {};
        }
        return {
            "read_only_options": (map ctx.read_only_opt_th.doCastWithOverrides($1,
                exists $1.path ? {"path": cast<list<string>>($1.path)} : {}), info.read_only_options),
        };
    }

    #! Returns the casts of typed members inherited from BaseOptionInfo on a serialized option
    static private:internal hash<auto> getBaseOptionOverrides(hash<auto> opt, hash<MetadataDeserializeContext> ctx) {
        return {
            "sensitive_entries": deserialize_sensitive_entries(opt, ctx),
            "allowed_values": (exists opt.allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), opt.allowed_values
                : NOTHING),
            "element_allowed_values": (exists opt.element_allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), opt.element_allowed_values
                : NOTHING),
            "messages": (exists opt.messages
                ? map cast<hash<UiMessageInfo>>($1), opt.messages
                : NOTHING),
        };
    }

    #! Returns the casts of the processing and billing metadata of a serialized app or action (qore#6736)
    static private:internal hash<auto> getProcessingBillingOverrides(hash<auto> info, hash<MetadataDeserializeContext> ctx) {
        return {
            "processing": (info.processing ? ctx.processing_th.doCast(info.processing) : NOTHING),
            "billing": (info.billing ? ctx.billing_th.doCast(info.billing) : NOTHING),
        };
    }

    #! Packs the action summary file of a metadata cache
    /** @param summaries the serialized action summaries, keyed by app, then by action, in sorted order

        @return the compressed file contents

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available
    */
    static private:internal binary packActionSummaryChunk(hash<auto> summaries) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot write data provider metadata";
%else
        return compress(msgpack_pack(summaries, MSGPACK_QORE_MODE));
%endif
    }

    #! Unpacks the action summary file of a metadata cache
    /** @param data the compressed file contents

        @return the serialized action summaries, keyed by app, then by action

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available, or the file does not hold a hash
    */
    static private:internal hash<auto> unpackActionSummaryChunk(binary data) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read data provider metadata";
%else
        auto summaries = msgpack_unpack(uncompress_to_binary(data), MSGPACK_QORE_MODE);
        switch (summaries.typeCode()) {
            case NT_HASH:
                return summaries;
            case NT_NOTHING:
                return {};
        }
        throw "PROVIDER-INDEX-ERROR", sprintf("the action summary file must hold a hash; got %s instead",
            summaries.type());
%endif
    }

    #! Returns an empty data provider index with all map fields initialized
    static private:internal hash<DataProviderIndexInfo> createEmptyDataProviderIndex() {
        return <DataProviderIndexInfo>{
            "factorymap": {},
            "appmap": {},
            "schememap": {},
            "altmap": {},
            "appinfomap": {},
            "actioninfomap": {},
            "top_actioninfomap": {},
        };
    }

    #! Refuses a change of the process-wide provider index or its configuration to sandboxed code and to code
    #! restricted from external information
    /** The index, its cache, its logger and its configuration are used by every caller of the module, so a change that
        one sandboxed tenant made would change them for the others (qore#6747).

        @param what what the change does, for the error

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed or restricted from external information
    */
    private:internal static checkChange(string what) {
        # also code that a sandbox governs through a policy barrier (qore#6744), and code restricted from external
        # information (qore#6948)
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            throw "PROVIDER-INDEX-REGISTRATION-DENIED", sprintf("sandboxed code and code restricted from external "
                "information cannot %s the process-wide data provider index", what);
        }
    }

    #! Refuses a change of the published index to code that may not change it
    /** The index that the host published (the files in the configured index directory), the configured index
        directory, the index build mode and the apps and actions cached in the index are the host's, and are used by
        the whole process; the files also by the other processes that read the same directory.  Only code that may
        register process-wide functionality
        (@ref Qore::SandboxManager::isProcessWideRegistrationAllowed() "SandboxManager::isProcessWideRegistrationAllowed()")
        and that may read external information
        (@ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), as the
        host's code can, may write, replace or hide it (see @ref providerindexutil_published_index; qore#7611).

        For the code of the modules that build the index (\c ProviderIndex).

        @param method the qualified name of the public method that is called, for the error
        @param what what the change does, for the error of sandboxed code

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information
    */
    static private checkPublishedIndexChange(string method, string what) {
        ProviderIndexUtil::checkChange(what);
        # the index directory is information about the host, which such code may not read (qore#7597); the module
        # writes no files there for it, and changes nothing that the host published there (qore#7611)
        if (!SandboxManager::callerMayReadExternalInfo()) {
            throw "INVALID-FUNCTION-ACCESS", sprintf("%s(): the data provider index that the host published in its "
                "index directory, which the calling code may not read (PO_NO_EXTERNAL_INFO), can be changed only by "
                "code that may read external information", method);
        }
    }

    #! Sets or clears the global logger
    /** @param logger the global data provider logger

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed, or the logger records the provenance
        of a sandbox, runs the code of a sandboxed Program, or cannot be checked
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information: the module's diagnostics,
        which the logger receives, name the index directory, the files in it and the IDs of the process (see
        @ref providerindexutil_external_info)

        @note the logger and its reachable parent loggers, appenders, layouts, filters, queues and thread pools (also
        behind one or more @ref Logger::LoggerWrapper "LoggerWrapper" instances) are shared via
        @ref Logger::LoggerWrapper::shareLoggerGraph() "LoggerWrapper::shareLoggerGraph()" so that restricted callers
        (including sandboxes with an isolation domain) can write log lines through it while remaining unable to change
        levels, appenders, layouts, filters, queues, thread pools or files.  An appender attached after
        setGlobalLogger() is not shared automatically; share it with @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()" or call setGlobalLogger() again.  An error raised by an appender itself (such
        as a write or disk-full error) propagates to the caller rather than being silently dropped.
    */
    static setGlobalLogger(*LoggerInterface logger) [dom=PROCESS_CONTROL] {
        # the logger is process-wide and receives the messages of every caller (qore#6747, qore#6948)
        ProviderIndexUtil::checkChange("set the logger of");
        # the logger receives the module's diagnostics, which name the host's index directory (qore#7597)
        if (!SandboxManager::callerMayReadExternalInfo()) {
            throw "INVALID-FUNCTION-ACCESS", "ProviderIndexUtil::setGlobalLogger(): the logger receives the module's "
                "diagnostics, which name the host's data provider index directory and the IDs of the process, which "
                "the calling code may not read (PO_NO_EXTERNAL_INFO)";
        }
        # the logger is checked and marked for every caller that checkChange() accepted (code that no sandbox
        # governs, also code that only its parse options restrict, such as PO_NO_FILESYSTEM): code that a sandbox
        # governs that the host lends it cannot change it unchecked (qore#6948)
        if (logger) {
            if (!SandboxManager::markProcessWideRegistrationOf("set the logger of the process-wide data "
                    "provider index", logger)) {
                throw "PROVIDER-INDEX-REGISTRATION-DENIED", "cannot set the logger of the process-wide data provider "
                    "index with a logger that records the provenance of a sandbox, runs the code of a sandboxed Program, "
                    "or cannot be checked";
            }
            LoggerWrapper::shareLoggerGraph(logger);
        }
        ProviderIndexUtil::logger = logger;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the global data provider logger
    /** @return the configured logger, or @ref nothing "NOTHING" when no logger is set or the caller may not use it:
        when it has no terminal I/O, is sandboxed, or may not read external information, as the logger receives the
        module's diagnostics, which name the index directory, the files in it and the IDs of the process (see
        @ref providerindexutil_external_info)

        Module-generated diagnostics may still reach the logger while serving a restricted caller (see
        @ref sandbox_process_wide_registries).
    */
    static *LoggerInterface getGlobalLogger() {
        if (!ProviderIndexUtil::mayUseGlobalLogger() || !SandboxManager::callerMayReadExternalInfo()) {
            return;
        }
        return logger;
    }

    #! Writes the data provider index to the configured directory
    /** @param h the index
        @param delta the time taken to create the index
        @param summary summary information about the index
        @param write_canonical_yaml if @ref True, the canonical index file (\c qore-data-index.yaml) is written too;
        see @ref writeDataProviderIndexByApp()

        @return information about the written index

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        @note The index is written one app at a time, so the complete serialized index is never held in memory

        @see writeDataProviderIndexByApp()
    */
    static hash<ProviderIndexInfo> writeDataProviderIndex(*hash<DataProviderIndexInfo> h, date delta,
            hash<auto> summary, *bool write_canonical_yaml) [dom=PROCESS_CONTROL,FILESYSTEM] {
        # the published index is the host's (qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::writeDataProviderIndex", "write");
        *hash<string, hash<string, hash<auto>>> actioninfomap = h.actioninfomap;
        hash<auto> maps = h ? (h - ("actioninfomap", "top_actioninfomap")) : {};
        return writeDataProviderIndexByApp(maps, keys actioninfomap, *hash<string, hash<auto>> sub (string app) {
            return actioninfomap{app};
        }, delta, summary, write_canonical_yaml);
    }

    #! Writes the data provider index, retrieving the actions of each app only while that app is written
    /** The app-sharded metadata cache and the routing index are written in one pass over the apps, so that only one
        app's actions are held in memory at a time; apps and map entries are written in sorted order, so the same
        index is always written identically.

        The routing index and the metadata cache are the published index: the routing index holds the index maps
        and the digest of the metadata cache manifest, which holds the size and digest of each app's metadata.  Each
        metadata cache file is named after the digest of its contents, so publishing an index never changes a file
        that the previous index references; the routing index is replaced last, which publishes the new index
        atomically, and the files that it no longer references are then removed.

        The canonical index file (\c qore-data-index.yaml) holds the complete index as YAML; it is many times larger
        than the other files, and no reader needs it, so it is only written if requested, or if the
        @ref ProviderIndexCanonicalYamlEnvVar "QORE_PROVIDER_INDEX_CANONICAL_YAML" environment variable is set, or
        if MessagePack support is not available, since the metadata cache cannot be written without it; otherwise
        any canonical index file left by an earlier index is removed.  The same YAML can be produced from a
        published index with @ref dumpIndexYaml().

        @param maps0 the \c factorymap, \c appmap, \c schememap, and \c appinfomap members of the index, and
        optionally its \c factoryinfomap member; if \c factoryinfomap is not given, the index does not record factory
        info, and readers load the factory modules to get it; the info of a factory that is not in \c factorymap is
        not written, so an index read with @ref readSerializedDataProviderIndex() can be updated and written again;
        optionally also its \c failuremap member, the failures of the apps and actions that could not be initialized
        (see @ref DataProviderIndexInfo::failuremap), which are written to the metadata cache only; if it is not
        given, the index does not record failures
        @param action_apps the apps that have actions
        @param get_app_actions returns the actions of the given app, keyed by action name, in the serialized form
        stored in the index
        @param delta the time taken to create the index
        @param summary summary information about the index
        @param write_canonical_yaml if @ref True, the canonical index file is written too

        @return information about the written index

        @throw PROVIDER-INDEX-ERROR the index directory cannot be written to, or
        the metadata cache or routing index cannot be written when no canonical index file is written
        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index

        @par Example:
        @code{.py}
# publish an index that also includes qore-data-index.yaml for a consumer that still reads it
hash<ProviderIndexInfo> info = ProviderIndexUtil::writeDataProviderIndexByApp(maps, keys actions,
    *hash<auto> sub (string app) { return actions{app}; }, now_us() - start, {}, True);
        @endcode

        @since ProviderIndexUtil 1.2
    */
    static hash<ProviderIndexInfo> writeDataProviderIndexByApp(hash<auto> maps0, *list<string> action_apps,
            code get_app_actions, date delta, hash<auto> summary, *bool write_canonical_yaml)
            [dom=PROCESS_CONTROL,FILESYSTEM] {
        # the published index is the host's; its result and errors name the index directory (qore#7597, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::writeDataProviderIndexByApp", "write");
        return writeDataProviderIndexByAppIntern(maps0, action_apps, get_app_actions, delta, summary,
            write_canonical_yaml);
    }

    #! Writes the data provider index; see writeDataProviderIndexByApp()
    static private:internal hash<ProviderIndexInfo> writeDataProviderIndexByAppIntern(hash<auto> maps0,
            *list<string> action_apps, code get_app_actions, date delta, hash<auto> summary,
            *bool write_canonical_yaml) {
        # a caller's literal may be narrowed (e.g. hash<string, hash<string, string>>), and adding the altmap member
        # would throw
        hash<auto!> maps = maps0;
        # verify that the target directory can be written to before writing anything
        tryGetIndexDirIntern(True, True);

        bool canonical = write_canonical_yaml || parse_boolean(canonical_yaml_setting);
%ifdef NoMsgPack
        # the metadata cache is written with MessagePack, so without it the canonical index file is the only index
        canonical = True;
        bool write_cache = False;
%else
        bool write_cache = True;
%endif

        foreach string key in (("factorymap", "appmap", "schememap")) {
            if (exists maps{key}) {
                maps{key} = sortIndexMap(maps{key}, True);
            }
        }
        # the factory info is kept consistent with the factorymap, so that a caller that updates an index read
        # before, removing factories from its factorymap, never publishes the info of a factory that is not in it
        if (exists maps.factoryinfomap) {
            maps.factoryinfomap = (map {$1.key: $1.value}, maps.factoryinfomap.pairIterator(),
                exists maps.factorymap{$1.key}) ?? {};
        }

        hash<string, bool> app_set = (map {$1: True}, keys maps.appinfomap) ?? {};
        map app_set{$1} = True, action_apps;
        hash<string, bool> action_app_set = (map {$1: True}, action_apps) ?? {};

        string path = getIndexPathIntern("data");
        int size = 0;
        # metadata cache chunks; without a canonical index file, any chunk that cannot be written fails the write,
        # otherwise the optional cache is not written
        hash<string, DataProviderMetadataCacheChunkInfo> chunks = {};

        *File f;
        *string tmp_path;
        on_error if (tmp_path) {
            try {
                unlink(tmp_path);
            } catch (hash<ExceptionInfo> ex) {
                # ignore errors removing the temporary file; the original error must be propagated
            }
        }
        code<nothing(string)> write = sub (string str) {
            f.write(str);
            size += str.size();
        };
        if (canonical) {
            tmp_path = ProviderIndexUtil::getTempPath(path);
            f = new File();
            f.open2(path: tmp_path, flags: O_CREAT | O_TRUNC | O_WRONLY, mode: IndexFileMode);
            writeCanonicalMaps(write, maps, getCanonicalMapNames(exists maps.factoryinfomap));
        }

        bool actions_written;
        # the actions declaring an alternative to their app's scheme connection, recorded in the routing index so
        # that a consumer can find them without reading the metadata of every app
        hash<string, hash<string, bool>> altmap = {};
        # the action summaries of every app, written to a file of their own so that actions can be listed without
        # reading the metadata of any app
        hash<auto> action_summaries = {};
        # the type table of each app whose option type descriptions refer to one, written to the canonical index
        # file once, after the actions
        hash<auto> typegraphmap = {};
        foreach string app in (sort(keys app_set)) {
            *hash<auto> actions;
            if (action_app_set{app}) {
                actions = sortIndexMap(get_app_actions(app), False);
                foreach hash<auto> action in (actions.pairIterator()) {
                    if (declaresConnectionAlternative(action.value)) {
                        altmap{app}{action.key} = True;
                    }
                }
            }
            if (canonical && exists actions) {
                if (*hash<auto> type_graph = writeCanonicalAppActions(write, app, actions, !actions_written)) {
                    typegraphmap{app} = type_graph;
                }
                actions_written = True;
            }
%ifndef NoMsgPack
            if (write_cache) {
                try {
                    binary data = packMetadataCacheChunk(app, maps.appinfomap{app}, actions);
                    string sha256 = digest("sha256", data).toHex();
                    writeFileAtomic(getMetadataCacheChunkPath(app, sha256, MetadataCacheVersion), data);
                    chunks{app} = <DataProviderMetadataCacheChunkInfo>{
                        "size": data.size(),
                        "sha256": sha256,
                        "info": maps.appinfomap{app},
                    };
                    if (actions) {
                        action_summaries{app} = map {$1.key: getSerializedActionSummary($1.value)},
                            actions.pairIterator();
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (!canonical) {
                        rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider metadata of app %y: "
                            "%s: %s", app, ex.err, ex.desc);
                    }
                    addDiagnostic(ProviderIndexDiagnosticReason::MetadataCacheWriteFailed);
                    logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider metadata cache: %s",
                        get_exception_string(ex));
                    write_cache = False;
                }
            }
%endif
        }
        if (canonical) {
            if (!actions_written && action_apps) {
                write("actioninfomap: {}\n");
            }
            if (typegraphmap) {
                writeCanonicalMaps(write, {"typegraphmap": typegraphmap}, ("typegraphmap",));
            }
            # found while the actions were written, so it follows them
            writeCanonicalMaps(write, {"altmap": altmap}, ("altmap",));
            # ensure that the data is on disk before the file is renamed over the target
            f.sync();
            f.close();
            rename(tmp_path, path);
            remove tmp_path;
        }

        # the info of the indexed factories, if the index records it
        *hash<DataProviderMetadataCacheChunkInfo> factories;
%ifndef NoMsgPack
        if (write_cache && exists maps.factoryinfomap) {
            try {
                binary data = packFactoryInfoChunk(maps.factoryinfomap);
                string sha256 = digest("sha256", data).toHex();
                writeFileAtomic(getMetadataCacheChunkPath("", sha256, MetadataCacheVersion), data);
                factories = <DataProviderMetadataCacheChunkInfo>{
                    "size": data.size(),
                    "sha256": sha256,
                };
            } catch (hash<ExceptionInfo> ex) {
                if (!canonical) {
                    rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider factory info: %s: %s",
                        ex.err, ex.desc);
                }
                addDiagnostic(ProviderIndexDiagnosticReason::MetadataCacheWriteFailed);
                logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider metadata cache: %s",
                    get_exception_string(ex));
                write_cache = False;
            }
        }
%endif

        # the failures of the apps and actions that could not be initialized, if the index records them
        *hash<DataProviderMetadataCacheChunkInfo> failures;
%ifndef NoMsgPack
        if (write_cache && exists maps.failuremap) {
            try {
                binary data = packFailureInfoChunk(maps.failuremap);
                string sha256 = digest("sha256", data).toHex();
                writeFileAtomic(getMetadataCacheChunkPath("", sha256, MetadataCacheVersion), data);
                failures = <DataProviderMetadataCacheChunkInfo>{
                    "size": data.size(),
                    "sha256": sha256,
                };
            } catch (hash<ExceptionInfo> ex) {
                if (!canonical) {
                    rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider failures: %s: %s",
                        ex.err, ex.desc);
                }
                addDiagnostic(ProviderIndexDiagnosticReason::MetadataCacheWriteFailed);
                logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider metadata cache: %s",
                    get_exception_string(ex));
                write_cache = False;
            }
        }
%endif

        # the action summaries of every app
        *hash<DataProviderMetadataCacheChunkInfo> summaries;
%ifndef NoMsgPack
        if (write_cache) {
            try {
                binary data = packActionSummaryChunk(action_summaries);
                string sha256 = digest("sha256", data).toHex();
                writeFileAtomic(getMetadataCacheChunkPath("", sha256, MetadataCacheVersion), data);
                summaries = <DataProviderMetadataCacheChunkInfo>{
                    "size": data.size(),
                    "sha256": sha256,
                };
            } catch (hash<ExceptionInfo> ex) {
                if (!canonical) {
                    rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider action summaries: %s: "
                        "%s", ex.err, ex.desc);
                }
                addDiagnostic(ProviderIndexDiagnosticReason::MetadataCacheWriteFailed);
                logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider metadata cache: %s",
                    get_exception_string(ex));
                write_cache = False;
            }
        }
%endif
        remove action_summaries;

        *string cache_sha256;
        int cache_size = 0;
        if (write_cache) {
            try {
                binary manifest = packMetadataCacheManifest(chunks, factories, summaries, failures);
                cache_sha256 = digest("sha256", manifest).toHex();
                writeFileAtomic(getMetadataCachePath(cache_sha256), manifest);
                cache_size = manifest.size() + ((foldl $1 + $2, (map $1.size, chunks.iterator())) ?? 0)
                    + (factories.size ?? 0) + (summaries.size ?? 0) + (failures.size ?? 0);
            } catch (hash<ExceptionInfo> ex) {
                if (!canonical) {
                    rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider metadata cache "
                        "manifest: %s: %s", ex.err, ex.desc);
                }
                remove cache_sha256;
                addDiagnostic(ProviderIndexDiagnosticReason::MetadataCacheWriteFailed);
                logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider metadata cache: %s",
                    get_exception_string(ex));
            }
        }

        # the routing index is written last: replacing it publishes the new index
        maps.altmap = altmap;
        int routing_size;
        try {
            if (canonical) {
                # the file is read as binary data, since converting it to a string would double the memory used
                routing_size = writeRoutingDataProviderIndex(maps, cache_sha256,
                    digest("sha256", ReadOnlyFile::readBinaryFile(path)).toHex(), hstat(path).size);
            } else {
                routing_size = writeRoutingDataProviderIndex(maps, cache_sha256);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (!canonical) {
                rethrow "PROVIDER-INDEX-ERROR", sprintf("cannot write the data provider routing index: %s: %s",
                    ex.err, ex.desc);
            }
            addDiagnostic(ProviderIndexDiagnosticReason::RoutingIndexWriteFailed);
            logDiagnostic(LoggerLevel::LevelWarn, "Unable to write the optional data provider routing index: %s",
                get_exception_string(ex));
            return <ProviderIndexInfo>{
                "path": path,
                "size": size,
                "delta": delta,
                "summary": summary,
            };
        }

        removeUnreferencedIndexFiles(cache_sha256 ? chunks : NOTHING, cache_sha256, canonical,
            cache_sha256 ? factories.sha256 : NOTHING, cache_sha256 ? summaries.sha256 : NOTHING,
            cache_sha256 ? failures.sha256 : NOTHING);

        return <ProviderIndexInfo>{
            "path": canonical ? path : getIndexPathIntern("routing"),
            "size": canonical ? size : routing_size + cache_size,
            "delta": delta,
            "summary": summary,
        };
    }

    #! Returns the names of the maps written first to the canonical index file, in the order written
    /** @param factory_info @ref True if the index records factory info
    */
    static private:internal list<string> getCanonicalMapNames(bool factory_info) {
        list<string> rv = ("factorymap", "appmap", "schememap", "appinfomap");
        # an index that does not record factory info has no factoryinfomap member, as in earlier versions
        if (factory_info) {
            rv += "factoryinfomap";
        }
        return rv;
    }

    #! Writes the \c factorymap, \c appmap, \c schememap, and \c appinfomap members of the canonical index file
    /** @param write writes a string to the output
        @param maps the maps; every map is written, even if empty, so that the same index is always written
        identically
        @param names the maps to write, in the order written
    */
    static private:internal writeCanonicalMaps(code<nothing(string)> write, hash<auto> maps,
            list<string> names = ("factorymap", "appmap", "schememap", "appinfomap")) {
        foreach string key in (names) {
            write(make_yaml({key: ((key == "appinfomap" || key == "factoryinfomap")
                ? sortIndexMap(maps{key}, False)
                : maps{key}) ?? {}}, BlockStyle));
        }
    }

    #! Writes the actions of one app to the \c actioninfomap member of the canonical index file
    /** The actions are written in the stored form (see @ref IndexedTypeGraphForm), in which the option type
        descriptions refer to one type table of the app, which the caller writes once to the \c typegraphmap member

        @param write writes a string to the output
        @param app the app name
        @param actions the app's actions in the serialized form stored in the index
        @param first @ref True if this is the first app written, in which case the \c actioninfomap key is written
        first

        @return the app's stored type table, if its option type descriptions refer to one
    */
    static private:internal *hash<auto> writeCanonicalAppActions(code<nothing(string)> write, string app, hash<auto> actions,
            bool first) {
        if (first) {
            write("actioninfomap:\n");
        }
        hash<auto> stored = IndexedTypeGraphForm::getStoredForm(actions);
        # each app's entry is indented under the top-level key; strings are written in quoted flow style, so
        # indenting every line leaves their values unchanged
        string yaml = make_yaml({app: stored.actions}, BlockStyle);
        write("  " + replace(yaml.substr(0, -1), "\n", "\n  ") + "\n");
        return stored.type_graph;
    }

    #! Returns the given index map with its keys sorted
    /** @param h the map
        @param sort_values if @ref True, the keys of hash values are sorted too
    */
    static private:internal *hash<auto> sortIndexMap(*hash<auto> h, bool sort_values) {
        if (!h) {
            return h;
        }
        hash<auto> rv = {};
        foreach string key in (sort(keys h)) {
            auto value = h{key};
            if (sort_values && value.typeCode() == NT_HASH) {
                value = map {$1: value{$1}}, sort(keys value);
            }
            rv{key} = value;
        }
        return rv;
    }

    #! Returns the actions of an app in the form stored in a metadata cache chunk
    /** @param actions the app's serialized actions, whose option type descriptions give the type tables they refer
        to

        @return \c actions: the actions, sorted by name, whose option type descriptions refer to one type table;
        \c type_graph: the type table, if any description refers to one (see @ref IndexedTypeGraphForm)

        @throw PROVIDER-INDEX-ERROR a description refers to a type of a type table without giving the table, or to a
        type that its table does not have

        @since ProviderIndexUtil 1.2
    */
    static private hash<auto> getStoredAppActions(*hash<auto> actions) {
        return IndexedTypeGraphForm::getStoredForm(actions);
    }

    #! Returns @ref True if the given type description refers to a type of a type table
    /** Only the description itself is searched, not the types of the table it refers to; see
        @ref IndexedTypeGraphForm

        @param info a type description, which may be in serialized form

        @since ProviderIndexUtil 1.2
    */
    static private bool refersToTypeGraph(auto info) {
        return IndexedTypeGraphForm::refersToTypeGraph(info);
    }

    #! Adds the keys of the types of a type table that a type description refers to
    /** Only the description itself is searched, not the types of the table it refers to

        @param info a type description, which may be in serialized form
        @param refs the keys are added here, in the order in which the description refers to them

        @since ProviderIndexUtil 1.2
    */
    static private addTypeRefs(auto info, reference<list<string>> refs) {
        IndexedTypeGraphForm::addTypeRefs(info, \refs);
    }

    #! Packs one app's metadata into a metadata cache chunk
    /** The option type descriptions of the app's actions refer to one type table of the app, which is stored once
        (see @ref IndexedTypeGraphForm); the descriptions and the types of the type table are stored in the chunk's
        tables of distinct type and field descriptions (see @ref IndexedTypeTableBuilder), and each option refers to
        its description by its position in the type table

        @param app the app name
        @param app_info the app's serialized info, if any
        @param actions the app's serialized actions, if any

        @return the compressed chunk

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available

        @since ProviderIndexUtil 1.2
    */
    static private:internal binary packMetadataCacheChunk(string app, *hash<auto> app_info, *hash<auto> actions) {
        return packStoredMetadataCacheChunk(app, app_info, exists actions
            ? IndexedTypeGraphForm::getStoredForm(actions)
            : NOTHING);
    }

    #! Packs one app's metadata, with its actions in the stored form, into a metadata cache chunk
    /** @param app the app name
        @param app_info the app's serialized info, if any
        @param stored the app's actions in the stored form returned by
        @ref IndexedTypeGraphForm::getStoredForm(), if the app has actions

        @return the compressed chunk

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available

        @since ProviderIndexUtil 1.2
    */
    static private binary packStoredMetadataCacheChunk(string app, *hash<auto> app_info, *hash<auto> stored) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot write data provider metadata";
%else
        hash<DataProviderIndexInfo> app_index = createEmptyDataProviderIndex();
        # the connection alternatives of all apps are recorded in the routing index
        remove app_index.altmap;
        if (exists app_info) {
            app_index.appinfomap{app} = app_info;
        }
        IndexedTypeTableBuilder types();
        if (exists stored) {
            hash<auto> app_actions = {};
            foreach hash<auto> action in (stored.actions.pairIterator()) {
                app_actions{action.key} = types.addActionTypes(action.value);
            }
            app_index.actioninfomap{app} = app_actions;
            # the option type descriptions of the app refer to one type table, which is stored once
            if (stored.type_graph) {
                types.addTypeGraph(stored.type_graph);
            }
        }
        # type descriptions repeat many keys and values, so chunks compress by about 10 times
        return compress(msgpack_pack({"index": app_index} + types.getTables(), MSGPACK_QORE_MODE));
%endif
    }

    #! Unpacks a metadata cache chunk
    /** @param data the compressed chunk
        @param version the metadata cache version of the chunk; by default, the current version, as for the chunks
        written by the workers of an index build
        @param restore @ref True if the actions will be restored by getIndexedAction(), in which case each action of
        a chunk that stores its type descriptions in tables refers to the tables with the @ref IndexedTypeTableKey
        key, so that each description is restored once; @ref False to return the actions in their serialized form,
        in which every option type description is a complete description, and a description that refers to the types
        of the app's type table gives the table in \c type_graph (see @ref IndexedTypeGraphForm)

        @return the chunk's index, with the app's info and actions

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available, or a type description refers to a
        description that is not in the chunk

        @since ProviderIndexUtil 1.2
    */
    static private hash<DataProviderIndexInfo> unpackMetadataCacheChunk(binary data,
            int version = MetadataCacheVersion, bool restore = False) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read data provider metadata";
%else
        auto chunk = msgpack_unpack(uncompress_to_binary(data), MSGPACK_QORE_MODE);
        if (version < MetadataCacheTypeTableVersion) {
            return cast<hash<DataProviderIndexInfo>>(chunk);
        }
        if (chunk.typeCode() != NT_HASH || chunk.index.typeCode() != NT_HASH) {
            throw "PROVIDER-INDEX-ERROR", sprintf("a metadata cache chunk of version %d must be a hash with an "
                "\"index\" hash; got %s instead", version, chunk.typeCode() == NT_HASH ? chunk.index.type()
                : chunk.type());
        }
        hash<DataProviderIndexInfo> rv = cast<hash<DataProviderIndexInfo>>(chunk.index);
        if (!rv.actioninfomap) {
            return rv;
        }
        # the tables are kept with the actions that are to be restored, for every caller
        hash<auto> tables = {
            "types": chunk.types,
            "fields": chunk.fields,
            "type_graph": version >= MetadataCacheTypeGraphVersion ? chunk.type_graph : NOTHING,
        };
        IndexedTypeTable types = restore ? runSharedBuild("type-table", tables) : sharedOp("type-table", tables);
        foreach hash<auto> app in (rv.actioninfomap.pairIterator()) {
            hash<auto> app_actions = {};
            foreach hash<auto> action in (app.value.pairIterator()) {
                if (restore) {
                    hash<auto> raw = action.value;
                    raw{IndexedTypeTableKey} = types;
                    app_actions{action.key} = raw;
                } else {
                    app_actions{action.key} = types.expandActionTypes(action.value);
                }
            }
            rv.actioninfomap{app.key} = app_actions;
        }
        return rv;
%endif
    }

    #! Serializes plain data exactly, preserving Qore types
    /** @param value the value to serialize

        @return the serialized value

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available

        @since ProviderIndexUtil 1.2
    */
    static private binary packIndexData(auto value) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot write data provider metadata";
%else
        return msgpack_pack(value, MSGPACK_QORE_MODE);
%endif
    }

    #! Deserializes data serialized with packIndexData()
    /** @param data the serialized value

        @return the value

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available

        @since ProviderIndexUtil 1.2
    */
    static private auto unpackIndexData(binary data) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read data provider metadata";
%else
        return msgpack_unpack(data, MSGPACK_QORE_MODE);
%endif
    }

    #! Packs the metadata cache manifest
    /** @param chunks the chunks written
        @param factories the size and digest of the factory info file, if the index records factory info
        @param summaries the size and digest of the action summary file
        @param failures the size and digest of the failure file, if the index records failures

        @return the packed manifest
    */
    static private:internal binary packMetadataCacheManifest(hash<string, DataProviderMetadataCacheChunkInfo> chunks,
            *hash<DataProviderMetadataCacheChunkInfo> factories, *hash<DataProviderMetadataCacheChunkInfo> summaries,
            *hash<DataProviderMetadataCacheChunkInfo> failures) {
        hash<DataProviderMetadataCacheManifest> manifest = <DataProviderMetadataCacheManifest>{
            "version": MetadataCacheVersion,
            "apps": chunks,
        };
        # a manifest without the member does not record factory info
        if (factories) {
            manifest.factories = factories;
        }
        if (summaries) {
            manifest.actions = summaries;
        }
        # a manifest without the member does not record failures
        if (failures) {
            manifest.failures = failures;
        }
        return packIndexData(manifest);
    }

    #! Removes the index files that the routing index just written does not reference
    /** A metadata cache file is only ever reached through the routing index: the manifest through the digest that
        the routing index records, and each app's chunk through the manifest, which records its size and digest.
        Once a new routing index has been written, the files that only the previous index referenced can never be
        read again, so they are removed rather than left to accumulate; this includes the files of an app that is no
        longer indexed, and the files of metadata cache versions that named them after their apps.

        Removal is deliberately driven by the manifest rather than by comparing against the modules present:
        the manifest is what the reader consults, so "unreferenced" is exactly "unreachable".

        A canonical index file is removed if the routing index was published without one, so that it can never be
        mistaken for the current index.

        @param chunks the chunks that the manifest references, if a metadata cache was written
        @param manifest_sha256 the digest of the manifest, if a metadata cache was written
        @param canonical @ref True if a canonical index file was written with the routing index
        @param factories_sha256 the digest of the factory info file that the manifest references, if any
        @param summaries_sha256 the digest of the action summary file that the manifest references, if any
        @param failures_sha256 the digest of the failure file that the manifest references, if any

        @par Example
        Uninstalling a provider module and rebuilding the index removes that app's chunk, so the index directory
        holds one chunk per indexed app and nothing else.

        @note Errors are logged and ignored: failing to remove a stale file must never fail an index write, because
        the index itself is already published at this point.
    */
    static private:internal removeUnreferencedIndexFiles(*hash<string, DataProviderMetadataCacheChunkInfo> chunks,
            *string manifest_sha256, bool canonical, *string factories_sha256, *string summaries_sha256,
            *string failures_sha256) {
        *string dir = tryGetIndexDirIntern();
        if (!dir.val()) {
            return;
        }
        hash<string, bool> keep = (map {basename(getMetadataCacheChunkPath($1.key, $1.value.sha256,
            MetadataCacheVersion)): True}, chunks.pairIterator()) ?? {};
        if (manifest_sha256) {
            keep{basename(getMetadataCachePath(manifest_sha256))} = True;
        }
        if (factories_sha256) {
            keep{basename(getMetadataCacheChunkPath("", factories_sha256, MetadataCacheVersion))} = True;
        }
        if (summaries_sha256) {
            keep{basename(getMetadataCacheChunkPath("", summaries_sha256, MetadataCacheVersion))} = True;
        }
        if (failures_sha256) {
            keep{basename(getMetadataCacheChunkPath("", failures_sha256, MetadataCacheVersion))} = True;
        }
        try {
            Dir d();
            d.chdir(dir);
            # chunks, current and legacy manifests; temporary files of a concurrent write never match
            foreach string name in (d.listFiles("^qore-data-index(-manifest)?(-[0-9a-f]{64})?\\.msgpack$")) {
                if (keep{name}) {
                    continue;
                }
                removeIndexFile(dir + DirSep + name);
            }
        } catch (hash<ExceptionInfo> ex) {
            addDiagnostic(ProviderIndexDiagnosticReason::StaleIndexScanFailed);
            logDiagnostic(LoggerLevel::LevelWarn, "Unable to scan the data provider index directory for stale metadata "
                "cache files: %s: %s", ex.err, ex.desc);
        }
        if (!canonical) {
            string path = getIndexPathIntern("data", dir);
            if (hlstat(path)) {
                removeIndexFile(path);
            }
        }
    }

    #! Removes a stale index file, logging any error
    static private:internal removeIndexFile(string path) {
        try {
            unlink(path);
        } catch (hash<ExceptionInfo> ex) {
            addDiagnostic(ProviderIndexDiagnosticReason::StaleIndexFileRemoveFailed);
            logDiagnostic(LoggerLevel::LevelWarn, "Unable to remove stale data provider index file %y: %s: %s", path, ex.err,
                ex.desc);
        }
    }

    #! Reads a published index from its routing index and metadata cache, without the canonical index file
    /** The routing index and the metadata cache are the published index; a canonical index file
        (\c qore-data-index.yaml), which holds the same metadata uncompressed and as text, and so is many times
        larger, is only published on request.  This reads the compact files and verifies them: the routing index
        against its own checksum, the metadata cache manifest against the digest recorded in the routing index, and
        each app's metadata, the factory info, the failures, and the action summaries against the sizes and digests
        recorded in the manifest.  The action summaries are not returned, since they are taken from the actions.

        @param dir the index directory
        @param per_app optional code called with each app's name, info, and actions, in app name order, as each
        app's metadata is read; the index then holds only its \c factorymap, \c appmap, \c schememap, and any
        \c altmap, \c factoryinfomap, and \c failuremap members, so the metadata of only one app is in memory at a
        time

        @return the index, or @ref nothing if the directory holds no routing index with a metadata cache, or if the
        files are inconsistent; if the index was published with a canonical index file, the caller can then read it

        @par Example:
        @code{.py}
*hash<SerializedDataProviderIndexInfo> info = ProviderIndexUtil::readSerializedDataProviderIndex(dir);
if (info) {
    printf("%d apps; index %s\n", info.index.appinfomap.size(), info.sha256);
}
        @endcode

        @note Any canonical index file is not read, so its content is not verified against the digest recorded in
        the routing index
        @note With @a per_app, apps are passed on as they are verified, so if @ref nothing is returned, the apps
        already passed must be discarded; an exception raised by @a per_app is passed on to the caller

        @since ProviderIndexUtil 1.2
    */
    static *hash<SerializedDataProviderIndexInfo> readSerializedDataProviderIndex(string dir,
            *code<nothing(string, *hash<auto>, *hash<auto>)> per_app) [dom=FILESYSTEM] {
        return readSerializedIndexIntern(dir, True, per_app);
    }

    #! Returns the digest and size of a published index from its routing index and metadata cache
    /** Verifies the same files as @ref readSerializedDataProviderIndex() and returns the same digest and size, but
        does not unpack any metadata, so it can cheaply check whether an index read before has changed.

        @param dir the index directory

        @return the digest and size of the index, with no \c index member, or @ref nothing if
        @ref readSerializedDataProviderIndex() would return @ref nothing

        @since ProviderIndexUtil 1.2
    */
    static *hash<SerializedDataProviderIndexInfo> getSerializedDataProviderIndexSource(string dir) [dom=FILESYSTEM] {
        return readSerializedIndexIntern(dir, False);
    }

    #! Writes a published index as YAML in the format of the canonical index file
    /** Builds the YAML from the routing index and the metadata cache, so the canonical index file, which is not
        published by default, never needs to be stored for a person to read the index.  The metadata of one app at
        a time is held in memory; when the output is written to a file or to standard output, it is written as each
        app is read.

        The YAML of the whole index is the canonical index file that
        @ref writeDataProviderIndexByApp() would have written for the index, except that an index in which no app
        has actions has no \c actioninfomap member.  The YAML of one app has the \c appmap, \c appinfomap, and
        \c actioninfomap members of the index restricted to that app.

        @param dir the index directory; if not given, the configured index directory
        @param app the app to write; if not given, the whole index is written
        @param output_path the file to write the YAML to, or \c "-" for standard output; if not given, the YAML
        is returned

        @return the YAML, if no @a output_path is given

        @throw PROVIDER-INDEX-ERROR the directory holds no published index with a routing index and metadata cache,
        or the files are inconsistent, or the app is not in the index, or MessagePack support is not
        available
        @throw INVALID-FUNCTION-ACCESS \a dir is not given and the calling code may not read external information,
        as the errors name the configured index directory (see @ref providerindexutil_external_info)

        @par Example:
        @code{.py}
# write the actions indexed for OpenSearch for review
ProviderIndexUtil::dumpIndexYaml(NOTHING, "OpenSearch", "/tmp/opensearch-index.yaml");
        @endcode

        From the command line:
        @verbatim
qore -l ProviderIndexUtil -e 'ProviderIndexUtil::dumpIndexYaml(NOTHING, NOTHING, "-");' > qore-data-index.yaml
        @endverbatim

        @since ProviderIndexUtil 1.2
    */
    static *string dumpIndexYaml(*string dir, *string app, *string output_path) [dom=FILESYSTEM] {
        if (!dir.val()) {
            # the errors name the directory
            ProviderIndexUtil::checkExternalInfo("dumpIndexYaml");
        }
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read the data provider metadata";
%else
        if (!dir.val()) {
            dir = tryGetIndexDirIntern(True);
        }
        *hash<CompactIndexInfo> compact = readCompactIndex(dir);
        if (!compact) {
            throw "PROVIDER-INDEX-ERROR", sprintf("%y does not hold a published data provider index with a "
                "consistent routing index and metadata cache", dir);
        }
        hash<string, DataProviderMetadataCacheChunkInfo> apps = compact.manifest.apps;
        if (exists app && !apps{app}) {
            throw "PROVIDER-INDEX-ERROR", sprintf("app %y is not in the data provider index in %y", app, dir);
        }

        *string rv;
        *File f;
        code<nothing(string)> write;
        if (output_path == "-") {
            write = sub (string str) {
                stdout.write(str);
            };
        } else if (output_path.val()) {
            f = new File();
            f.open2(output_path, O_CREAT | O_TRUNC | O_WRONLY, IndexFileMode);
            write = sub (string str) {
                f.write(str);
            };
        } else {
            rv = "";
            write = sub (string str) {
                rv += str;
            };
        }

        hash<DataProviderRoutingIndexInfo> routing = compact.routing;
        list<string> dump_apps;
        if (exists app) {
            dump_apps = (app,);
            writeCanonicalMaps(write, {
                "appmap": exists routing.appmap{app} ? {app: routing.appmap{app}} : {},
                "appinfomap": exists apps{app}.info ? {app: apps{app}.info} : {},
            }, ("appmap", "appinfomap"));
        } else {
            dump_apps = sort(keys apps);
            hash<auto> maps = {
                "factorymap": routing.factorymap,
                "appmap": routing.appmap,
                "schememap": routing.schememap,
                "appinfomap": (map {$1.key: $1.value.info}, apps.pairIterator(), exists $1.value.info),
            };
            if (compact.manifest.factories) {
                *hash<string, hash<auto>> factoryinfomap = readFactoryInfoChunk(compact.manifest.factories,
                    compact.manifest.version, dir);
                if (!exists factoryinfomap) {
                    throw "PROVIDER-INDEX-ERROR", sprintf("the data provider factory info in the data provider index "
                        "in %y is corrupt", dir);
                }
                maps.factoryinfomap = factoryinfomap;
            }
            writeCanonicalMaps(write, maps, getCanonicalMapNames(exists maps.factoryinfomap));
        }
        bool actions_written;
        # the type table of each app whose option type descriptions refer to one, written once after the actions
        hash<auto> typegraphmap = {};
        foreach string chunk_app in (dump_apps) {
            hash<DataProviderMetadataCacheChunkInfo> info = apps{chunk_app};
            binary data = ReadOnlyFile::readBinaryFile(getMetadataCacheChunkPath(chunk_app, info.sha256,
                compact.manifest.version, dir));
            if (data.size() != info.size || digest("sha256", data).toHex() != info.sha256) {
                throw "PROVIDER-INDEX-ERROR", sprintf("the metadata of app %y in the data provider index in %y is "
                    "corrupt", chunk_app, dir);
            }
            *hash<auto> actions = unpackMetadataCacheChunk(data, compact.manifest.version, False)
                .actioninfomap{chunk_app};
            if (exists actions) {
                if (*hash<auto> type_graph = writeCanonicalAppActions(write, chunk_app, actions, !actions_written)) {
                    typegraphmap{chunk_app} = type_graph;
                }
                actions_written = True;
            }
        }
        if (typegraphmap) {
            writeCanonicalMaps(write, {"typegraphmap": typegraphmap}, ("typegraphmap",));
        }
        # the complete index records its connection alternatives after its actions, like the canonical index
        # file; a routing index published before version 4 does not record them
        if (!exists app && compact.routing.version >= 4) {
            writeCanonicalMaps(write, {"altmap": compact.routing.altmap}, ("altmap",));
        }
        if (f) {
            f.close();
        }
        return rv;
%endif
    }

    #! Reads and verifies a published index from its routing index and metadata cache
    /** @param dir the index directory
        @param unpack @ref True to unpack the metadata, @ref False to only verify it
        @param per_app optional code called with each app's metadata; see readSerializedDataProviderIndex()
    */
    static private:internal *hash<SerializedDataProviderIndexInfo> readSerializedIndexIntern(string dir, bool unpack,
            *code<nothing(string, *hash<auto>, *hash<auto>)> per_app) {
%ifdef NoMsgPack
        return;
%else
        # an exception raised by the caller's code is not an error reading the index
        bool per_app_error;
        try {
            *hash<CompactIndexInfo> compact = readCompactIndex(dir);
            if (!compact) {
                return;
            }

            int size = compact.size;
            *hash<string, hash<auto>> factoryinfomap;
            if (*hash<auto> factories = compact.manifest.factories) {
                binary data = ReadOnlyFile::readBinaryFile(getMetadataCacheChunkPath("", factories.sha256,
                    compact.manifest.version, dir));
                if (data.size() != factories.size || digest("sha256", data).toHex() != factories.sha256) {
                    return;
                }
                size += data.size();
                if (unpack) {
                    factoryinfomap = unpackFactoryInfoChunk(data);
                }
            }
            *hash<string, list<hash<auto>>> failuremap;
            if (*hash<auto> failures = compact.manifest.failures) {
                binary data = ReadOnlyFile::readBinaryFile(getMetadataCacheChunkPath("", failures.sha256,
                    compact.manifest.version, dir));
                if (data.size() != failures.size || digest("sha256", data).toHex() != failures.sha256) {
                    return;
                }
                size += data.size();
                if (unpack) {
                    failuremap = unpackFailureInfoChunk(data);
                }
            }
            # the action summaries are not returned, since they are taken from the actions, but a copy of the index
            # without them is incomplete
            if (*hash<auto> summaries = compact.manifest.actions) {
                binary data = ReadOnlyFile::readBinaryFile(getMetadataCacheChunkPath("", summaries.sha256,
                    compact.manifest.version, dir));
                if (data.size() != summaries.size || digest("sha256", data).toHex() != summaries.sha256) {
                    return;
                }
                size += data.size();
            }
            hash<auto> appinfomap = {};
            hash<auto> actioninfomap = {};
            foreach string app in (sort(keys compact.manifest.apps)) {
                hash<DataProviderMetadataCacheChunkInfo> chunk_info = compact.manifest.apps{app};
                binary data = ReadOnlyFile::readBinaryFile(getMetadataCacheChunkPath(app, chunk_info.sha256,
                    compact.manifest.version, dir));
                if (data.size() != chunk_info.size || digest("sha256", data).toHex() != chunk_info.sha256) {
                    return;
                }
                size += data.size();
                if (unpack) {
                    hash<DataProviderIndexInfo> chunk = unpackMetadataCacheChunk(data, compact.manifest.version,
                        False);
                    if (per_app) {
                        per_app_error = True;
                        per_app(app, chunk.appinfomap{app}, chunk.actioninfomap{app});
                        per_app_error = False;
                        continue;
                    }
                    if (exists chunk.appinfomap{app}) {
                        appinfomap{app} = chunk.appinfomap{app};
                    }
                    if (exists chunk.actioninfomap{app}) {
                        actioninfomap{app} = chunk.actioninfomap{app};
                    }
                }
            }

            hash<SerializedDataProviderIndexInfo> rv = <SerializedDataProviderIndexInfo>{
                "sha256": digest("sha256", compact.routing_data).toHex(),
                "size": size,
            };
            if (unpack) {
                rv.index = {
                    "factorymap": compact.routing.factorymap ?? {},
                    "appmap": compact.routing.appmap ?? {},
                    "schememap": compact.routing.schememap ?? {},
                };
                # a routing index published before version 4 does not record the declarations
                if (compact.routing.version >= 4) {
                    rv.index.altmap = compact.routing.altmap ?? {};
                }
                # an index that does not record factory info has no member
                if (exists factoryinfomap) {
                    rv.index.factoryinfomap = factoryinfomap;
                }
                # an index that does not record failures has no member
                if (exists failuremap) {
                    rv.index.failuremap = failuremap;
                }
                if (!per_app) {
                    rv.index += {
                        "appinfomap": appinfomap,
                        "actioninfomap": actioninfomap,
                    };
                }
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            # the index is not missing if the reader was ended
            if (per_app_error || IndexStopErrors{ex.err}) {
                rethrow;
            }
            # a missing or unreadable file, as while files are copied
            logDiagnostic(LoggerLevel::LevelDebug, "Cannot read the data provider metadata cache in %y: %s: %s", dir, ex.err,
                ex.desc);
        }
%endif
    }

    #! Reads and verifies the routing index and metadata cache manifest of a published index
    /** @param dir the index directory

        @return the routing index and manifest, or @ref nothing if the directory holds no routing index with a
        metadata cache, or if they are inconsistent

        @throw any error reading the files
    */
    static private:internal *hash<CompactIndexInfo> readCompactIndex(string dir) {
        string routing_path = getIndexPathIntern("routing", dir);
        if (!is_file(routing_path)) {
            return;
        }
        binary routing_data = ReadOnlyFile::readBinaryFile(routing_path);
        *hash<DataProviderRoutingIndexInfo> routing = parseRoutingIndex(routing_data);
        if (!routing || !checkRoutingIndex(routing, routing_data) || !checkMetadataCacheVersion(routing.metadata_cache_version)
                || !routing.metadata_cache_sha256) {
            return;
        }

        binary manifest_data = ReadOnlyFile::readBinaryFile(getMetadataCachePath(routing.metadata_cache_sha256,
            routing.metadata_cache_version, dir));
        if (digest("sha256", manifest_data).toHex() != routing.metadata_cache_sha256) {
            return;
        }
        *hash<DataProviderMetadataCacheManifest> manifest =
            cast<*hash<DataProviderMetadataCacheManifest>>(unpackIndexData(manifest_data));
        if (!manifest || manifest.version != routing.metadata_cache_version) {
            return;
        }
        return <CompactIndexInfo>{
            "routing": routing,
            "routing_data": routing_data,
            "manifest": manifest,
            "size": routing_data.size() + manifest_data.size(),
        };
    }

    #! Parses a routing index
    /** Every routing index has its checksum on its last line; the text before it is parsed, and must not have a
        member that decodes to the name of the checksum, so that the checksum of the index is the one on its last line

        @return the routing index, or @ref nothing if the file does not end with its checksum, or the text before it
        is not a mapping or has a member named like the checksum
    */
    static private:internal *hash<DataProviderRoutingIndexInfo> parseRoutingIndex(binary data) {
        *hash<RoutingIndexParts> parts = splitRoutingIndex(data.toString("UTF-8"));
        if (!parts) {
            return;
        }
        auto body = parse_yaml(parts.body);
        if (body.typeCode() != NT_HASH || body.hasKey("routing_sha256")) {
            return;
        }
        return cast<hash<DataProviderRoutingIndexInfo>>(body + {"routing_sha256": parts.sha256});
    }

    #! Splits a routing index file into the text before its last line and the checksum on its last line
    /** @return the parts, or @ref nothing if the last line is not exactly \c routing_sha256: followed by a space and
        the checksum (64 lower-case hexadecimal digits) in double quotes, and a line feed
    */
    static private:internal *hash<RoutingIndexParts> splitRoutingIndex(string text) {
        if (text.length() < 2 || text.substr(-1) != "\n") {
            return;
        }
        int pos = text.rfind("\n", text.length() - 2) + 1;
        *string sha256 = (text.substr(pos) =~ x/^routing_sha256: "([0-9a-f]{64})"\n$/)[0];
        if (!exists sha256) {
            return;
        }
        return <RoutingIndexParts>{
            "body": text.substr(0, pos),
            "sha256": sha256,
        };
    }

    #! Returns @ref True if the routing index has a supported version and matches its checksum
    /** @param routing the parsed routing index
        @param data the routing index file that \a routing was parsed from

        The checksum is verified with the bytes of the file, never with a serialization of the parsed index, so that
        the result does not depend on the YAML emitter
    */
    static private:internal bool checkRoutingIndex(hash<DataProviderRoutingIndexInfo> routing, binary data) {
        if (routing.version < MinRoutingIndexVersion || routing.version > RoutingIndexVersion) {
            return False;
        }
        string text = data.toString("UTF-8");
        *string hashed = routing.version >= RoutingIndexFileChecksumVersion
            ? getRoutingIndexChecksumText(text)
            : getLegacyRoutingIndexChecksumText(text);
        return exists hashed && routing.routing_sha256 == digest("sha256", hashed).toHex();
    }

    #! Returns the text covered by the checksum of a routing index of version 5 or later
    /** The checksum covers the bytes of the file before its last line, including the line feed that ends them; the
        last line holds the checksum and nothing else (see @ref splitRoutingIndex()), and the file has no carriage
        returns; no member before it decodes to the name of the checksum (see @ref parseRoutingIndex())

        @param text the routing index file

        @return the text that the checksum covers, or @ref nothing if the file does not have this form
    */
    static private:internal *string getRoutingIndexChecksumText(string text) {
        if (text.find("\r") >= 0) {
            return;
        }
        return splitRoutingIndex(text).body;
    }

    #! Returns the last line of a routing index file of version 5 or later, which holds its checksum
    static private:internal string getRoutingIndexChecksumLine(string sha256) {
        return sprintf("routing_sha256: \"%s\"\n", sha256);
    }

    #! Returns the text covered by the checksum of a routing index before version 5
    /** These checksums are the digest of the YAML of the members in @ref RoutingIndexLegacyChecksumKeys, in that
        order; the writer emitted each member with the same text in the file, so the text is assembled from the
        blocks of the file. The file is split strictly, and any line that is not part of a known member's block means
        that the checksum cannot be verified: each block starts with a line at column 0 that names a known member
        (\c "name:" followed by a space or the end of the line) that no earlier block named, and its other lines are
        indented with a space or empty (the emitter writes empty lines in multi-line quoted scalars, such as mapping
        keys with line feeds); comments, document markers, carriage returns, an empty line before the first block, a
        line after the one-line checksum block and any other line at column 0 are rejected

        @param text the routing index file

        @return the text that the checksum covers, or @ref nothing if the file cannot be split into these blocks
    */
    static private:internal *string getLegacyRoutingIndexChecksumText(string text) {
        if (text.find("\r") >= 0 || text.length() < 2 || text.substr(-1) != "\n") {
            return;
        }
        hash<string, string> blocks();
        *string key;
        foreach string line in (text.substr(0, -1).split("\n")) {
            # an empty line never starts a block: the emitter writes one inside a multi-line quoted scalar, such as a
            # mapping key with a line feed, which it writes in single-quoted style
            if (line == "" || line.substr(0, 1) == " ") {
                if (!exists key || key == "routing_sha256") {
                    return;
                }
                blocks{key} += line + "\n";
                continue;
            }
            *string name = (line =~ x/^([a-z][a-z0-9_]*):(?: |$)/)[0];
            if (!exists name || exists blocks{name}
                    || (name != "routing_sha256" && !inlist(name, RoutingIndexLegacyChecksumKeys))) {
                return;
            }
            key = name;
            blocks{key} = line + "\n";
        }
        foreach string required in (RoutingIndexLegacyRequiredKeys) {
            if (!exists blocks{required}) {
                return;
            }
        }
        return foldl $1 + $2, (map blocks{$1}, RoutingIndexLegacyChecksumKeys, exists blocks{$1});
    }

    #! Returns @ref True if the given metadata cache version can be read
    static private:internal bool checkMetadataCacheVersion(*int version) {
        return exists version && version >= MinMetadataCacheVersion && version <= MetadataCacheVersion;
    }

    #! Returns @ref True if a canonical index file was published with the given routing index
    static private:internal bool isCanonicalRoutingIndex(hash<DataProviderRoutingIndexInfo> routing) {
        # a version 2 routing index was always published with a canonical index file
        return routing.version < 3 || routing.canonical_yaml;
    }

    #! Reads the complete data provider index from the configured directory
    /** The index currently published is read, independently of the index state of the process.

        @return the index, or @ref nothing if no index is published, or it cannot be read, in which case the error
        is reported by @ref getIndexReadError()
    */
    static *hash<DataProviderIndexInfo> readDataProviderIndex() {
        *hash<DataProviderRoutingIndexInfo> routing = readValidRoutingIndex();
        if (!routing.metadata_cache_sha256) {
            return deserializeDataProviderIndex(readCanonicalDataProviderIndex());
        }
        bool failed;
        *hash<DataProviderIndexInfo> cache;
        if (*hash<DataProviderMetadataCacheManifest> manifest =
                readMetadataCacheManifestFile(routing.metadata_cache_sha256, routing.metadata_cache_version)) {
            cache = readMetadataCacheChunks(manifest, NOTHING, True, \failed);
            cache += getRoutingIndexPayload(routing);
            if (manifest.factories) {
                cache.factoryinfomap = readFactoryInfoChunk(manifest.factories, manifest.version);
                if (!exists cache.factoryinfomap) {
                    failed = True;
                }
            }
            # the failures are only recorded in the metadata cache; if they cannot be read, the error is reported
            # by getIndexReadError(), and the index is returned without them
            if (manifest.failures) {
                cache.failuremap = readFailureInfoChunk(manifest.failures, manifest.version);
            }
        } else {
            failed = True;
        }
        if (failed) {
            cache = readCanonicalDataProviderIndex() ?? cache;
        }
        return deserializeDataProviderIndex(cache);
    }

    #! Returns the size in bytes of the largest canonical index file that is read
    /** @return the value of the @ref ProviderIndexMaxCanonicalSizeEnvVar "QORE_PROVIDER_INDEX_MAX_CANONICAL_BYTES"
        environment variable when the module was loaded if it is a positive integer, otherwise
        @ref DefaultMaxCanonicalIndexSize "DefaultMaxCanonicalIndexSize"

        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information (see
        @ref providerindexutil_external_info)

        @since ProviderIndexUtil 1.2
    */
    static int getMaxCanonicalIndexSize() {
        ProviderIndexUtil::checkExternalInfo("getMaxCanonicalIndexSize");
        return getMaxCanonicalIndexSizeIntern();
    }

    #! Returns the size in bytes of the largest canonical index file that is read, for the module's own use
    static private:internal int getMaxCanonicalIndexSizeIntern() {
        *string value = max_canonical_size_setting;
        if (value =~ /^[0-9]+$/ && value.toInt() > 0) {
            return value.toInt();
        }
        return DefaultMaxCanonicalIndexSize;
    }

    #! Reads the published index into a new index state, without changing the state of the process
    /** @param eager if @ref True, the metadata cache manifest is read and verified now; otherwise it is read when
        metadata is first needed

        @return the index state; the state of an index that is not published, or that cannot be read, has no apps,
        in which case the error is reported by @ref getIndexReadError()
    */
    static private:internal hash<IndexStateInfo> readIndexState(bool eager) {
        # each read of the index reports its own errors
        clearIndexReadError();
        hash<IndexStateInfo> rv = getEmptyIndexState();
        *string sha256;
        *hash<DataProviderRoutingIndexInfo> routing = readValidRoutingIndex(\sha256);
        if (routing) {
            rv.index.factorymap = routing.factorymap ?? {};
            rv.index.appmap = routing.appmap ?? {};
            rv.index.schememap = routing.schememap ?? {};
            # a routing index published before version 4 does not record the declarations
            rv.index.altmap = routing.version >= 4 ? (routing.altmap ?? {}) : NOTHING;
            # the metadata is read from the metadata cache, or the canonical index file, when it is needed
            rv.deferred = True;
            rv.sha256 = sha256;
            if (routing.metadata_cache_sha256) {
                rv.metadata_cache_sha256 = routing.metadata_cache_sha256;
                rv.metadata_cache_version = routing.metadata_cache_version;
                if (eager) {
                    rv.manifest = readMetadataCacheManifestFile(routing.metadata_cache_sha256,
                        routing.metadata_cache_version);
                    rv.manifest_checked = True;
                }
            }
            return rv;
        }
        *hash<DataProviderIndexInfo> canonical = readCanonicalDataProviderIndex();
        if (canonical) {
            # the canonical index file holds every action, so the declarations are found in it
            if (!exists canonical.altmap) {
                canonical.altmap = getConnectionAlternativeMap(canonical.actioninfomap);
            }
            rv.raw_appinfomap = canonical.appinfomap ?? {};
            rv.raw_actioninfomap = canonical.actioninfomap ?? {};
            rv.canonical_apps = map {$1: True}, keys rv.raw_appinfomap;
            # the metadata maps are rebuilt from the typed metadata when it is restored
            canonical.appinfomap = {};
            canonical.actioninfomap = {};
            canonical.top_actioninfomap = {};
            rv.index = canonical;
        }
        return rv;
    }

    #! Returns the state of an index with no apps
    static private:internal hash<IndexStateInfo> getEmptyIndexState() {
        return <IndexStateInfo>{
            "index": createEmptyDataProviderIndex(),
        };
    }

    #! Writes the compact routing sidecar for a data provider index
    /** @param h the index maps
        @param cache_sha256 the digest of the metadata cache manifest, if written
        @param data_sha256 the digest of the canonical index file, if written
        @param data_size the size of the canonical index file, if written

        @return the size of the routing index
    */
    static private:internal int writeRoutingDataProviderIndex(*hash<auto> h, *string cache_sha256, *string data_sha256,
            *int data_size) {
        hash<auto> sidecar = getRoutingIndexPayload(h) + {
            "version": RoutingIndexVersion,
            "altmap": h.altmap ?? {},
        };
        if (data_sha256) {
            sidecar.data_sha256 = data_sha256;
            sidecar.data_size = data_size;
        }
        sidecar.canonical_yaml = exists data_sha256;
        if (cache_sha256) {
            sidecar.metadata_cache_version = MetadataCacheVersion;
            sidecar.metadata_cache_sha256 = cache_sha256;
        }
        # the checksum covers the bytes of the file before its last line, which holds the checksum
        string yaml = make_yaml(sidecar, BlockStyle);
        if (yaml.substr(-1) != "\n" || yaml.find("\r") >= 0) {
            throw "PROVIDER-INDEX-ERROR", sprintf("the YAML of the routing index cannot be checksummed: %y", yaml);
        }
        yaml += getRoutingIndexChecksumLine(digest("sha256", yaml).toHex());
        return writeIndexText(yaml, "routing", 0s, {}).size;
    }

    #! Records and logs an error reading a published index
    /** @param err the error code
        @param desc the error description
    */
    static private:internal setIndexReadError(string err, string desc) {
        recordIndexReadError(sprintf("%s: %s", err, desc));
        addDiagnostic(ProviderIndexDiagnosticReason::IndexReadFailed);
        logDiagnostic(LoggerLevel::LevelError, "Error reading the data provider index: %s: %s", err, desc);
    }

    #! Records an error reading a published index
    /** While the index is reloaded, an error reading it in the reloading thread is recorded for the reload, and
        only reported by @ref getIndexReadError() if the reload fails, since the process keeps using its index then

        @param err the error, as \c "<code>: <description>"
    */
    static private:internal recordIndexReadError(string err) {
        ++read_failures;
        if (reload_tid == gettid()) {
            reload_read_error = err;
        } else {
            index_read_error = err;
        }
    }

    #! Clears the error reading a published index; see recordIndexReadError()
    static private:internal clearIndexReadError() {
        if (reload_tid == gettid()) {
            remove reload_read_error;
        } else {
            remove index_read_error;
            unkept_read_error = False;
        }
    }

    #! Reads and validates the routing index in the configured directory
    /** An index is published with a routing index and a metadata cache, and optionally with a canonical index file;
        this validates the routing index against its own checksum, and against the canonical index file if one was
        published with it.

        @param sha256 set to the digest of the routing index, if one is returned

        @return the routing index, or @ref nothing if it cannot be used, in which case the canonical index file is
        read if there is one; the returned routing index has a metadata cache with a supported version, or was
        published with a canonical index file; any error is reported by @ref getIndexReadError()
    */
    static private:internal *hash<DataProviderRoutingIndexInfo> readValidRoutingIndex(*reference<*string> sha256) {
        # skip silently when the index env var is not configured, as in readIndex()
        if (!ProviderIndexUtil::hasConfiguredIndexDirIntern()) {
            return;
        }
        string routing_path;
        *hash<StatInfo> routing_stat;
        *hash<DataProviderRoutingIndexInfo> routing;
        *string routing_sha256;
        binary data = binary();
        try {
            routing_path = getIndexPathIntern("routing");
            routing_stat = statIndexFile(routing_path);
            if (!routing_stat) {
                return;
            }
            data = readIndexFileBinary(routing_path);
            routing = parseRoutingIndex(data);
            routing_sha256 = digest("sha256", data).toHex();
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            # the routing index is replaced atomically, so a file that cannot be read is not a partial write
            setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("cannot read the routing index %y: %s: %s",
                routing_path ?? "<unknown>", ex.err, ex.desc));
            return;
        }
        if (!routing || !checkRoutingIndex(routing, data)) {
            setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("the routing index %y is corrupt or has an "
                "unsupported version (%y)", routing_path, routing.version));
            return;
        }

        bool canonical = isCanonicalRoutingIndex(routing);
        try {
            string data_path = getIndexPathIntern("data");
            *hash<StatInfo> data_stat = statIndexFile(data_path);
            if (data_stat) {
                if (canonical) {
                    # the canonical index can be large (hundreds of megabytes), so its digest is verified only if
                    # it may have changed since the routing index was written, which is always written after it:
                    # if its size is different, or it is newer than the routing index, as when it has been replaced
                    # or the files have been copied; reading it as binary data does not copy it into a string
                    if (routing.data_size != data_stat.size || data_stat.mtime > routing_stat.mtime) {
                        if (routing.data_sha256
                                != digest("sha256", readIndexFileBinary(data_path)).toHex()) {
                            # a canonical index file written after the routing index is the current index
                            return;
                        }
                    }
                } else if (data_stat.mtime > routing_stat.mtime) {
                    # a canonical index file left by an index published without one is removed after its routing
                    # index is written, so a newer one was written after it, and is the current index
                    return;
                }
            } else if (canonical && !routing.metadata_cache_sha256) {
                # no file holds the metadata of the index
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            # the canonical index file is read instead, which reports the error
            return;
        }

        if (!checkMetadataCacheVersion(routing.metadata_cache_version) || !routing.metadata_cache_sha256) {
            if (!canonical) {
                # the metadata cache is the only copy of the metadata of an index published without a canonical
                # file
                setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("the routing index %y has no metadata cache with "
                    "a supported version (%y)", routing_path, routing.metadata_cache_version));
                return;
            }
            # the canonical index file holds the metadata
            remove routing.metadata_cache_sha256;
            remove routing.metadata_cache_version;
        }
        sha256 = routing_sha256;
        return routing;
    }

    #! Returns the canonical routing payload for sidecar checksumming
    static private:internal hash<auto> getRoutingIndexPayload(*hash<auto> h) {
        return {
            "factorymap": h.factorymap ?? {},
            "appmap": h.appmap ?? {},
            "schememap": h.schememap ?? {},
        };
    }

    #! Reads deferred metadata from the metadata cache
    /** If the metadata cache cannot be read, the canonical index file is read in full, if there is one; otherwise,
        the metadata that could be read is returned, and the error is reported by @ref getIndexReadError().

        @param app an optional app name; when present, only that app's metadata is read
        @param actions if @ref False and no app is given, only the info of every app is read from the cache
    */
    static private:internal hash<RawMetadataIndexResult> readDeferredRawDataProviderIndex(*string app, bool actions = True) {
        bool failed;
        *hash<DataProviderIndexInfo> cache = readMetadataDataProviderIndex(app, actions || exists app, \failed);
        if (cache && !failed) {
            return <RawMetadataIndexResult>{
                "index": cache,
                "complete": !app && actions,
            };
        }

        bool canonical_failed;
        if (*hash<DataProviderIndexInfo> canonical = readCanonicalDataProviderIndex(\canonical_failed)) {
            return <RawMetadataIndexResult>{
                "index": canonical,
                "complete": True,
            };
        }
        # the apps whose metadata could be read are still used; if no metadata can be read, it is not read again
        return <RawMetadataIndexResult>{
            "index": cache,
            "complete": !cache || (!app && actions),
            "failed": failed || canonical_failed,
        };
    }

    #! Reads the canonical index file, if there is one
    /** @param failed set to @ref True if there is a canonical index file that cannot be read

        @return the index, or @ref nothing if there is no canonical index file, or if it cannot be read, in which
        case the error is reported by @ref getIndexReadError(); a file larger than @ref getMaxCanonicalIndexSize()
        is not read
    */
    static private:internal *hash<DataProviderIndexInfo> readCanonicalDataProviderIndex(*reference<bool> failed) {
        # a missing canonical index file is the normal state of an index published without one; it must not clear
        # an error reading the metadata cache
        if (!ProviderIndexUtil::hasConfiguredIndexDirIntern()) {
            return;
        }
        int failures = read_failures;
        on_exit if (read_failures != failures) {
            failed = True;
        }
        try {
            if (!statIndexFile(getIndexPathIntern("data"))) {
                return;
            }
            *hash<auto> index = readIndex("data");
            # the option type descriptions of an app that refer to its type table, which the file holds once, are
            # given the table
            if (index && (*hash<auto> typegraphmap = remove index.typegraphmap)) {
                index.actioninfomap = map {$1.key: IndexedTypeGraphForm::getSelfContainedForm($1.value,
                    typegraphmap{$1.key})}, index.actioninfomap.pairIterator();
            }
            return cast<*hash<DataProviderIndexInfo>>(index);
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            ++read_failures;
            addDiagnostic(ProviderIndexDiagnosticReason::IndexReadFailed);
            logDiagnostic(LoggerLevel::LevelError, "Ignoring error reading data provider index: %s", get_exception_string(ex));
        }
    }

    #! Returns @ref True if a read of the published index may settle the state of the process
    /** @param failed @ref True if the result of the read is degraded: what it was to read could not all be read

        A read that failed for code that may not change process-wide state (see
        @ref Qore::SandboxManager::isProcessWideRegistrationAllowed() "SandboxManager::isProcessWideRegistrationAllowed()")
        is not kept for the process, as its failure may come from that code's own restrictions: the next reader reads
        the index again, and the error of that read is reported by @ref getIndexReadError() until a read that is kept;
        what it could read is still given to that code
    */
    static private:internal bool keepsRead(bool failed) {
        if (!failed) {
            # the error of a read that was not kept is not that of the index of the process
            if (unkept_read_error && reload_tid != gettid()) {
                remove index_read_error;
                unkept_read_error = False;
            }
            return True;
        }
        if (SandboxManager::isProcessWideRegistrationAllowed()) {
            unkept_read_error = False;
            return True;
        }
        unkept_read_error = True;
        return False;
    }

    #! Reads and validates app-specific chunks from the MessagePack metadata cache of the process's index
    /** @param app an optional app name; when present, only that app's chunk is read
        @param actions if @ref False, the actions in each chunk are dropped as soon as it is read
        @param failed set to @ref True if the manifest or any chunk cannot be read, in which case the error is
        reported by @ref getIndexReadError(); the chunks that can be read are returned

        @return the metadata read, or @ref nothing if no metadata cache is published, or if its manifest cannot be
        read
    */
    static private:internal *hash<DataProviderIndexInfo> readMetadataDataProviderIndex(*string app, bool actions,
            reference<bool> failed) {
        *hash<DataProviderMetadataCacheManifest> manifest = readMetadataCacheManifest();
        if (!manifest) {
            # the routing index references a manifest that cannot be read
            failed = exists metadata_cache_sha256;
            return;
        }
        return readMetadataCacheChunks(manifest, app, actions, \failed);
    }

    #! Reads and validates app-specific chunks from a MessagePack metadata cache
    /** @param manifest the verified manifest
        @param app an optional app name; when present, only that app's chunk is read
        @param actions if @ref False, the actions in each chunk are dropped as soon as it is read
        @param failed set to @ref True if any chunk cannot be read, in which case the error is reported by
        @ref getIndexReadError(); the chunks that can be read are returned

        @return the metadata read
    */
    static private:internal hash<DataProviderIndexInfo> readMetadataCacheChunks(hash<DataProviderMetadataCacheManifest> manifest,
            *string app, bool actions, reference<bool> failed) {
        hash<DataProviderIndexInfo> rv = createEmptyDataProviderIndex();
        if (!app && !actions) {
            # the manifest holds the info of every app; the chunks also hold the actions of each app, which take
            # many times the memory of the app info while they are read
            rv.appinfomap = map {$1.key: $1.value.info}, manifest.apps.pairIterator(), exists $1.value.info;
            return rv;
        }
        list<string> apps = app ? (app,) : keys manifest.apps;
        foreach string chunk_app in (apps) {
            if (!exists manifest.apps{chunk_app}) {
                continue;
            }
            *hash<DataProviderIndexInfo> chunk = readMetadataCacheChunk(chunk_app, manifest.apps{chunk_app},
                manifest.version);
            if (!chunk) {
                failed = True;
                continue;
            }
            rv.appinfomap += chunk.appinfomap ?? {};
            if (actions) {
                rv.actioninfomap += chunk.actioninfomap ?? {};
            }
        }
        return rv;
    }

    #! Reads and validates the metadata cache manifest of the process's index once per process
    static private:internal *hash<DataProviderMetadataCacheManifest> readMetadataCacheManifest() {
        if (metadata_cache_manifest_checked) {
            return metadata_cache_manifest;
        }
        if (!metadata_cache_sha256) {
            metadata_cache_manifest_checked = True;
            return;
        }
        int failures = read_failures;
        *hash<DataProviderMetadataCacheManifest> manifest = readMetadataCacheManifestFile(metadata_cache_sha256,
            metadata_cache_version ?? MetadataCacheVersion);
        if (keepsRead(!manifest && read_failures != failures)) {
            metadata_cache_manifest = manifest;
            metadata_cache_manifest_checked = True;
        }
        return manifest;
    }

    #! Reads and validates a metadata cache manifest in the configured directory
    /** @param sha256 the digest of the manifest recorded in the routing index
        @param version the metadata cache version recorded in the routing index
        @param report if @ref False, an error reading the manifest is not reported

        @return the manifest, or @ref nothing if it cannot be read, in which case the error is reported by
        @ref getIndexReadError()
    */
    static private:internal *hash<DataProviderMetadataCacheManifest> readMetadataCacheManifestFile(string sha256,
            int version, bool report = True) {
%ifdef NoMsgPack
        if (report) {
            setIndexReadError("PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read the "
                "metadata cache");
        }
        return;
%else
        *string path;
        string err;
        try {
            path = getMetadataCachePath(sha256, version);
            binary data = readIndexFileBinary(path);
            if (digest("sha256", data).toHex() != sha256) {
                err = sprintf("the metadata cache manifest %y does not match the digest recorded in the routing "
                    "index", path);
            } else {
                *hash<DataProviderMetadataCacheManifest> manifest =
                    cast<*hash<DataProviderMetadataCacheManifest>>(unpackIndexData(data));
                if (manifest && manifest.version == version) {
                    return manifest;
                }
                err = sprintf("the metadata cache manifest %y has version %y; expecting %y", path, manifest.version,
                    version);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            err = sprintf("cannot read the metadata cache manifest %y: %s: %s", path ?? "<unknown>", ex.err,
                ex.desc);
        }
        if (report) {
            setIndexReadError("PROVIDER-INDEX-ERROR", err);
        }
%endif
    }

    #! Reads and validates one app-specific metadata cache chunk
    /** @param app the app name
        @param info the chunk's size and digest from the manifest
        @param version the metadata cache version

        @return the chunk, or @ref nothing if it cannot be read, in which case the error is reported by
        @ref getIndexReadError()
    */
    static private:internal *hash<DataProviderIndexInfo> readMetadataCacheChunk(string app,
            hash<DataProviderMetadataCacheChunkInfo> info, int version) {
        *string path;
        try {
            path = getMetadataCacheChunkPath(app, info.sha256, version);
            binary data = readIndexFileBinary(path);
            if (data.size() != info.size || digest("sha256", data).toHex() != info.sha256) {
                setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("the metadata of app %y in %y does not match the "
                    "size and digest recorded in the metadata cache manifest", app, path));
                return;
            }
            return unpackMetadataCacheChunk(data, version, True);
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("cannot read the metadata of app %y from %y: %s: %s",
                app, path ?? "<unknown>", ex.err, ex.desc));
        }
    }

    #! Reads and validates the factory info file of a metadata cache
    /** @param info the file's size and digest from the manifest
        @param version the metadata cache version
        @param dir the index directory; if not given, the configured index directory

        @return the factory info, or @ref nothing if it cannot be read, in which case the error is reported by
        @ref getIndexReadError()
    */
    static private:internal *hash<string, hash<auto>> readFactoryInfoChunk(hash<auto> info, int version, *string dir) {
        *string path;
        try {
            path = getMetadataCacheChunkPath("", info.sha256, version, dir);
            binary data = readIndexFileBinary(path);
            if (data.size() != info.size || digest("sha256", data).toHex() != info.sha256) {
                setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("the data provider factory info in %y does not "
                    "match the size and digest recorded in the metadata cache manifest", path));
                return;
            }
            return unpackFactoryInfoChunk(data);
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("cannot read the data provider factory info from %y: "
                "%s: %s", path ?? "<unknown>", ex.err, ex.desc));
        }
    }

    #! Packs the factory info of an index into a metadata cache file
    /** @param factoryinfomap the factory info, keyed by factory name

        @return the compressed file contents

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available
    */
    static private:internal binary packFactoryInfoChunk(hash<auto> factoryinfomap) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot write data provider metadata";
%else
        # type descriptions repeat many keys and values, so the file compresses by about 10 times
        return compress(msgpack_pack(sortIndexMap(factoryinfomap, False), MSGPACK_QORE_MODE));
%endif
    }

    #! Unpacks the factory info file of a metadata cache
    /** @param data the compressed file contents

        @return the factory info, keyed by factory name

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available
    */
    static private:internal hash<string, hash<auto>> unpackFactoryInfoChunk(binary data) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read data provider metadata";
%else
        return cast<hash<string, hash<auto>>>(msgpack_unpack(uncompress_to_binary(data), MSGPACK_QORE_MODE) ?? {});
%endif
    }

    #! Reads and validates the failure file of a metadata cache
    /** @param info the file's size and digest from the manifest
        @param version the metadata cache version
        @param dir the index directory; if not given, the configured index directory

        @return the failures, or @ref nothing if they cannot be read, in which case the error is reported by
        @ref getIndexReadError()
    */
    static private:internal *hash<string, list<hash<auto>>> readFailureInfoChunk(hash<auto> info, int version, *string dir) {
        *string path;
        try {
            path = getMetadataCacheChunkPath("", info.sha256, version, dir);
            binary data = readIndexFileBinary(path);
            if (data.size() != info.size || digest("sha256", data).toHex() != info.sha256) {
                setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("the data provider failures in %y do not match the "
                    "size and digest recorded in the metadata cache manifest", path));
                return;
            }
            return unpackFailureInfoChunk(data);
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                rethrow;
            }
            setIndexReadError("PROVIDER-INDEX-ERROR", sprintf("cannot read the data provider failures from %y: "
                "%s: %s", path ?? "<unknown>", ex.err, ex.desc));
        }
    }

    #! Packs the failures of an index into a metadata cache file
    /** @param failuremap the failures, keyed by app

        @return the compressed file contents

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available, or a failure is not a valid
        @ref ProviderIndexFailureInfo record
    */
    static private:internal binary packFailureInfoChunk(hash<auto> failuremap) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot write data provider metadata";
%else
        hash<auto> sorted = {};
        foreach string app in (sort(keys failuremap)) {
            # only valid records are written, as plain hashes
            sorted{app} = map {} + cast<hash<ProviderIndexFailureInfo>>($1), failuremap{app};
        }
        return compress(msgpack_pack(sorted, MSGPACK_QORE_MODE));
%endif
    }

    #! Unpacks the failure file of a metadata cache
    /** @param data the compressed file contents

        @return the failures, keyed by app

        @throw PROVIDER-INDEX-ERROR MessagePack support is not available, or the file does not hold a hash of lists
        of valid @ref ProviderIndexFailureInfo records
    */
    static private:internal hash<string, list<hash<auto>>> unpackFailureInfoChunk(binary data) {
%ifdef NoMsgPack
        throw "PROVIDER-INDEX-ERROR", "MessagePack support is not available; cannot read data provider metadata";
%else
        auto failures = msgpack_unpack(uncompress_to_binary(data), MSGPACK_QORE_MODE) ?? {};
        if (failures.typeCode() != NT_HASH) {
            throw "PROVIDER-INDEX-ERROR", sprintf("the failure file must hold a hash; got %s instead", failures.type());
        }
        hash<string, list<hash<auto>>> rv = {};
        foreach hash<auto> app in (failures.pairIterator()) {
            if (app.value.typeCode() != NT_LIST) {
                throw "PROVIDER-INDEX-ERROR", sprintf("the failures of app %y must be a list; got %s instead",
                    app.key, app.value.type());
            }
            list<hash<auto>> app_failures = ();
            foreach auto failure in (app.value) {
                if (failure.typeCode() != NT_HASH || failure.app !== app.key) {
                    throw "PROVIDER-INDEX-ERROR", sprintf("invalid failure of app %y: %y", app.key, failure);
                }
                # validates the record
                app_failures += {} + cast<hash<ProviderIndexFailureInfo>>(failure);
            }
            rv{app.key} = app_failures;
        }
        return rv;
%endif
    }

    #! Reconstructs typed app and action metadata in a serialized data provider index
    static private:internal *hash<DataProviderIndexInfo> deserializeDataProviderIndex(*hash<DataProviderIndexInfo> rv) {
        if (!rv) {
            return;
        }

        hash<MetadataDeserializeContext> ctx = createMetadataDeserializeContext();

        if (rv.appinfomap) {
            hash<auto> typed_apps = {};
            foreach hash<auto> i in (rv.appinfomap.pairIterator()) {
                try {
                    typed_apps{i.key} = deserializeAppInfo(i.value, ctx);
                } catch (hash<ExceptionInfo> ex) {
                    if (IndexStopErrors{ex.err}) {
                        rethrow;
                    }
                    # serialized entries must not be returned in place of typed ones
                    addDiagnostic(ProviderIndexDiagnosticReason::AppMetadataUnreadable, NOTHING, i.key);
                    logDiagnostic(LoggerLevel::LevelError, "Omitting app %y from the data provider index metadata; it "
                        "cannot be read: %s: %s", i.key, ex.err, ex.desc);
                }
            }
            rv.appinfomap = typed_apps;
        }
        # rebuilt from the typed action metadata; serialized entries from the file are never returned
        rv.top_actioninfomap = {};
        if (rv.actioninfomap) {
            try {
                rv.actioninfomap = deserializeActionsWithContext(rv.actioninfomap, ctx);
            } catch (hash<ExceptionInfo> ex) {
                if (IndexStopErrors{ex.err}) {
                    rethrow;
                }
                # serialized entries must not be returned in place of typed ones
                addDiagnostic(ProviderIndexDiagnosticReason::ActionsUnreadable);
                logDiagnostic(LoggerLevel::LevelError, "Ignoring error reading actions from the data provider index: %s",
                    get_exception_string(ex));
                rv.actioninfomap = {};
            }
            foreach hash<auto> i in (rv.actioninfomap.pairIterator()) {
                map rv.top_actioninfomap{i.key + "/" + $1.key} = $1.value, i.value.pairIterator();
            }
        }
        return rv;
    }

    #! Creates the shared context used to reconstruct typed provider metadata
    static private:internal hash<MetadataDeserializeContext> createMetadataDeserializeContext() {
        # dynamically load the DataProvider module; cannot be required or it would cause a circular dependency
        load_module("DataProvider");
        load_module("MapperUtil");

        hash<auto> type_map = Constant::forName("DataProvider::AbstractDataProviderTypeMap").getValue();
        StaticMethod get_indexed_dp_info = Class::forName("DataProvider::DataProvider")
            .findStaticMethod("getIndexedInfo").method;
        return <MetadataDeserializeContext>{
            "app_info_th": TypedHash::forName("DataProvider::DataProviderAppInfo"),
            "conn_opt_th": TypedHash::forName("ConnectionProvider::ConnectionOptionInfo"),
            "action_info_th": TypedHash::forName("DataProvider::DataProviderIndexedActionInfo"),
            "action_summary_th": TypedHash::forName("DataProvider::DataProviderIndexedActionSummaryInfo"),
            "option_info_th": TypedHash::forName("DataProvider::IndexedActionOptionInfo"),
            "type_info_th": TypedHash::forName("DataProvider::DataTypeInfo"),
            "field_info_th": TypedHash::forName("DataProvider::DataFieldInfo"),
            "type_opt_info_th": TypedHash::forName("DataProvider::DataProviderTypeOptionInfo"),
            "constraint_info_th": TypedHash::forName("DataProvider::DataTypeConstraintInfo"),
            "path_vars_th": TypedHash::forName("DataProvider::DataProviderPathVarInfo"),
            "dp_info_th": TypedHash::forName("DataProvider::IndexedDataProviderInfo"),
            "dp_opt_info_th": TypedHash::forName("DataProvider::IndexedDataProviderOptionInfo"),
            "dp_exp_info_th": TypedHash::forName("DataProvider::IndexedDataProviderExpressionInfo"),
            "mapper_key_info_th": TypedHash::forName("Mapper::MapperRuntimeKeyInfo"),
            "dp_msg_info_th": TypedHash::forName("DataProvider::IndexedDataProviderMessageInfo"),
            "dp_sig_info_th": TypedHash::forName("DataProvider::IndexedDataProviderSignatureTypeInfo"),
            "dp_arg_info_th": TypedHash::forName("DataProvider::DataProviderArgInfo"),
            "sensitive_entries_th": TypedHash::forName("DataProvider::SensitiveEntriesInfo"),
            "conn_pres_src_th": TypedHash::forName("DataProvider::ConnectionPresentationSource"),
            "read_only_opt_th": TypedHash::forName("DataProvider::DataProviderReadOnlyOption"),
            "processing_th": TypedHash::forName("DataProvider::DataProviderProcessingInfo"),
            "billing_th": TypedHash::forName("DataProvider::DataProviderBillingInfo"),
            "type_map": type_map,
            "type_info_map": (map {$1.key: $1.value.getInfo()}, type_map.pairIterator()),
            "shape_map": getDataProviderShapeMap(),
            "ui_view_map": Constant::forName("DataProvider::UiOptionViewMap").getValue(),
            "get_indexed_dp_info": hash<auto> sub (hash<auto> info, *bool tables) {
                return get_indexed_dp_info.call(info, tables);
            },
            "dp_option_members": Constant::forName("DataProvider::DataProviderInfoOptionMembers").getValue(),
        };
    }

    #! Reconstructs one typed app metadata hash
    static private:internal hash<auto> deserializeAppInfo(hash<auto> info, hash<MetadataDeserializeContext> ctx) {
        return ctx.app_info_th.doCastWithOverrides(info, getProcessingBillingOverrides(info, ctx) + (
            info.connection_options
            ? {
                "connection_options": ctx.conn_opt_th.doCastValuesWithOverrides(info.connection_options, map {
                    $1.key: getBaseOptionOverrides($1.value, ctx) + (exists $1.value.presentation_sources
                        ? {"presentation_sources": ctx.conn_pres_src_th.doCastValues($1.value.presentation_sources)}
                        : {}),
                }, info.connection_options.pairIterator()),
            }
            : {}
        ));
    }

    #! Reconstructs typed action metadata using a prepared context
    /** @param actioninfomap action metadata as stored in the index, keyed by app and then by action
        @param ctx the prepared deserialization context

        @return \c DataProvider::DataProviderIndexedActionInfo hashes keyed by app and then by action; every app in
        @a actioninfomap is present, but an action whose metadata cannot be read is logged and omitted
    */
    static private:internal hash<auto> deserializeActionsWithContext(
            hash<string, hash<string, hash<auto>>> actioninfomap,
            hash<MetadataDeserializeContext> ctx) {
        hash<auto> rv;
        foreach hash<auto> i in (actioninfomap.pairIterator()) {
            hash<auto> actions = {};
            foreach hash<auto> j in (i.value.pairIterator()) {
                try {
                    actions{j.key} = getIndexedAction(j.value, ctx, True);
                } catch (hash<ExceptionInfo> ex) {
                    if (IndexStopErrors{ex.err}) {
                        rethrow;
                    }
                    addDiagnostic(ProviderIndexDiagnosticReason::ActionUnreadable, NOTHING, i.key, j.key);
                    logDiagnostic(LoggerLevel::LevelError, "Omitting action %y of app %y from the data provider index "
                        "metadata; it cannot be read: %s: %s", j.key, i.key, ex.err, ex.desc);
                }
            }
            rv{i.key} = actions;
        }
        return rv;
    }

    #! Returns the given action as stored in the index as a DataProviderIndexedActionInfo hash
    /** For the tests of the index format, which inherit the class

        @param action the action as stored in the index

        @return a \c DataProvider::DataProviderIndexedActionInfo hash

        @throw PERMISSION-DENIED the calling code is restricted from loading modules or from reflection, which the
        restoration uses (qore#7044)
    */
    static private hash<auto> restoreIndexedAction(hash<auto> action) {
        if (SandboxManager::isCallerRestricted(DOM_MODULE | DOM_REFLECTION)) {
            throw "PERMISSION-DENIED", "the calling code may not restore an indexed action, as it is restricted from "
                "loading modules or from reflection";
        }
        return getIndexedAction(action, createMetadataDeserializeContext(), True);
    }

    #! Keep the existing tree form for small options, even in an action that also needs a type table
    private:internal static hash<auto> describeCachedOptions(*hash<auto> options) {
        hash<auto> descriptions = {};
        hash<auto> roots = {};
        list<string> large = ();
        *object builder;
        if (!options) {
            return descriptions;
        }
        foreach hash<auto> i in (options.pairIterator()) {
            # Leave an existing description to getOptionTypeInfo(), as for an indexed action.
            if (i.value.hasKey("type_info") && (i.value.type_info.typeCode() == NT_INT || i.value.type_info)) {
                continue;
            }
            auto type = i.value.type;
            if (type.typeCode() != NT_OBJECT) {
                continue;
            }
            string key = get_object_unique_hash(type);
            if (!roots.hasKey(key)) {
                try {
                    descriptions{i.key} = type.getInfo();
                    continue;
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "DATA-TYPE-INFO-ERROR") {
                        rethrow;
                    }
                }
                # As in getIndexedActionInfo(), DataProvider cannot be required here.
                if (!builder) {
                    builder = Class::forName("DataProvider::DataTypeGraphBuilder").newObject();
                }
                roots{key} = builder.add(type);
            }
            descriptions{i.key} = roots{key};
            push large, i.key;
        }
        if (builder) {
            # Attach the final table once all roots are known. Adding a type after handing out the
            # table would copy the previous table for each subsequent option.
            auto table = builder.getTypes();
            foreach string name in (large) {
                if (IndexedTypeGraphForm::refersToTypeGraph(descriptions{name})) {
                    descriptions{name}.type_graph = table;
                }
            }
        }
        return descriptions;
    }

    #! Returns the given action as a DataProviderIndexedActionInfo hash
    /** @param action the action as stored in the index, or a registered action
        @param ctx the prepared deserialization context
        @param indexed @ref True if @a action is stored in the index, in which case its nested data provider info
        is in serialized form
        @param cached_options the option descriptions for an action being added to the cache

        @return a \c DataProvider::DataProviderIndexedActionInfo hash
    */
    static private:internal hash<auto> getIndexedAction(hash<auto> action, hash<MetadataDeserializeContext> ctx,
            *bool indexed, *hash<auto> cached_options) {
        # the action would be indexed as one without options
        if (action.get_options) {
            throw "PROVIDER-INDEX-ERROR", sprintf("the options of action %y of app %y have not been built; get the "
                "action with DataProviderActionCatalog::getAppAction()", action.action, action.app);
        }
        # the type description tables of the action's chunk, if it stores its type descriptions in tables; a
        # registered action is a typed hash without this key
        *IndexedTypeTable types = action.hasKey(IndexedTypeTableKey) ? action{IndexedTypeTableKey} : NOTHING;
        # dynamic callbacks and output types are not indexed; earlier indexes may contain output types
        action -= ("output_type", "get_output_type", "get_dynamic_options", IndexedTypeTableKey);
        return ctx.action_info_th.doCastWithOverrides(action,
            getProcessingBillingOverrides(action, ctx) + getReadOnlyOptionsOverride(action, ctx) + {
            "path_vars": (action.path_vars
                ? ctx.path_vars_th.doCastValues(action.path_vars)
                : NOTHING),
            "options": (exists action.options ? ctx.option_info_th.doCastValuesWithOverrides(
                (map {$1.key: $1.value - "type"}, action.options.pairIterator()), map {
                $1.key: getBaseOptionOverrides($1.value, ctx) + {
                    "type_info": cached_options{$1.key} ?? getOptionTypeInfo(action, $1.key, $1.value, ctx, types),
                    "default_view": indexed ? ctx.ui_view_map{$1.value.default_view} : $1.value.default_view,
                }
            }, action.options.pairIterator()) : NOTHING),
            "data_provider_info": (action.data_provider_info
                ? (indexed
                    ? deserializeDataProviderInfo(action.data_provider_info, ctx)
                    : ctx.get_indexed_dp_info(action.data_provider_info, exists ctx.type_builder))
                : NOTHING),
        });
    }

    #! Returns the type description of an action option
    /** @param action the action
        @param name the option name
        @param option the option as stored in the index, or an option of a registered action
        @param ctx the prepared deserialization context
        @param types the type description tables of the action's chunk, if it stores its type descriptions in tables

        @return a \c DataProvider::DataTypeInfo hash; a description that refers to the types of the app's type table
        gives the table in \c type_graph
    */
    static private:internal hash<auto> getOptionTypeInfo(hash<auto> action, string name, hash<auto> option,
            hash<MetadataDeserializeContext> ctx, *IndexedTypeTable types) {
        # a registered action's option is a typed hash without this key; an option of a chunk that stores its type
        # descriptions in tables refers to its description by its position, which can be 0
        if (option.hasKey("type_info") && (option.type_info.typeCode() == NT_INT || option.type_info)) {
            hash<auto> rv = IndexedTypeTable::restoreTypeInfo(option.type_info, ctx, types);
            # a description that refers to the types of the app's type table gives the table, so that
            # DataProvider::AbstractDataProviderType::get() restores the type from the description alone
            if (types && types.hasTypeGraph() && !exists rv.type_graph
                    && IndexedTypeGraphForm::refersToTypeGraph(rv)) {
                rv.type_graph = types.getRestoredTypeGraph(ctx);
            }
            return rv;
        }
        switch (option.type.typeCode()) {
            case NT_OBJECT:
                # a registered action's option
                return ctx.type_builder
                    ? ctx.type_builder.getDescription(ctx.type_builder.add(option.type))
                    : option.type.getInfo();
            case NT_STRING:
                # a primitive type name from an index written before ProviderIndex 1.2
                return (ctx.type_map{option.type} ?? ctx.type_map."auto").getInfo();
        }
        if (exists option.type) {
            # types serialized by unreleased development versions of ProviderIndex 1.2 are not restored, since
            # restoring them loads the provider modules that define them
            addDiagnostic(ProviderIndexDiagnosticReason::OptionTypeUnreadable, NOTHING, action.app, action.action);
            logDiagnostic(LoggerLevel::LevelWarn, "The type of option %y of action %y of app %y in the data provider index "
                "cannot be read; the index must be recreated", name, action.action, action.app);
        }
        return ctx.type_map."auto".getInfo();
    }

    #! Returns the data provider info of an indexed action, with its types described by plain data
    /** The index holds the base type name of each type, which is described by the corresponding type in
        \c DataProvider::AbstractDataProviderTypeMap

        @param info the data provider info as stored in the index
        @param ctx the prepared deserialization context

        @return a \c DataProvider::IndexedDataProviderInfo hash
    */
    static private:internal hash<auto> deserializeDataProviderInfo(hash<auto> info, hash<MetadataDeserializeContext> ctx) {
        hash<auto> rv;
        foreach hash<auto> i in (info.pairIterator()) {
            if (i.key == "bulk_read_shapes" || i.key == "bulk_create_shapes" || i.key == "bulk_upsert_shapes") {
                rv{i.key} = map deserializeDataProviderShape($1, ctx.shape_map), i.value;
            } else {
                rv{i.key} = i.value;
            }
        }
        foreach string key in (ctx.dp_option_members) {
            if (rv{key}) {
                rv{key} = ctx.dp_opt_info_th.doCastValuesWithOverrides(
                    (map {$1.key: $1.value - "type"}, rv{key}.pairIterator()), map {
                    $1.key: getBaseOptionOverrides($1.value, ctx) + {
                        "type_info": (map getTypeInfoForName($1, ctx), $1.value.type),
                    },
                }, rv{key}.pairIterator());
            }
        }
        return ctx.dp_info_th.doCastWithOverrides(rv, {
            "expressions": (exists rv.expressions ? ctx.dp_exp_info_th.doCastValuesWithOverrides(
                (map {$1.key: $1.value - "return_type"}, rv.expressions.pairIterator()), map {
                $1.key: {
                    "args": (exists $1.value.args ? map ctx.dp_sig_info_th.doCastWithOverrides($1 - "type", {
                        "type_info": exists $1.type_info
                            ? IndexedTypeTable::restoreTypeInfo($1.type_info, ctx, NOTHING)
                            : getTypeInfoForName($1.type, ctx),
                    }), $1.value.args : NOTHING),
                    "arg_info": (exists $1.value.arg_info ? map ctx.dp_arg_info_th.doCastWithOverrides($1, {
                        "allowed_values": (exists $1.allowed_values
                            ? map cast<hash<AllowedValueInfo>>($1), $1.allowed_values
                            : NOTHING),
                        "element_allowed_values": (exists $1.element_allowed_values
                            ? map cast<hash<AllowedValueInfo>>($1), $1.element_allowed_values
                            : NOTHING),
                    }), $1.value.arg_info : NOTHING),
                    "return_type_info": exists $1.value.return_type_info
                        ? IndexedTypeTable::restoreTypeInfo($1.value.return_type_info, ctx, NOTHING)
                        : getTypeInfoForName($1.value.return_type, ctx),
                }
            }, rv.expressions.pairIterator()) : NOTHING),
            "events": (exists rv.events ? deserializeDataProviderMessages(rv.events, ctx) : NOTHING),
            "messages": (exists rv.messages ? deserializeDataProviderMessages(rv.messages, ctx) : NOTHING),
        } + (exists rv.mapper_keys
            ? {"mapper_keys": ctx.mapper_key_info_th.doCastValues(rv.mapper_keys)}
            # the member has a default value
            : {}));
    }

    #! Returns indexed event or message info, with the types described by plain data
    static private:internal hash<auto> deserializeDataProviderMessages(hash<auto> messages,
            hash<MetadataDeserializeContext> ctx) {
        return map {
            $1.key: ctx.dp_msg_info_th.doCast({
                "desc": $1.value.desc,
                "type_info": getTypeInfoForName($1.value.type, ctx),
            }),
        }, messages.pairIterator();
    }

    #! Returns the description of the type with the given base type name from the index
    static private:internal hash<auto> getTypeInfoForName(*string name, hash<MetadataDeserializeContext> ctx) {
        return ctx.type_info_map{name} ?? ctx.type_info_map."auto";
    }

    #! Returns the map used to deserialize data provider shapes from the provider index
    static private:internal hash<auto> getDataProviderShapeMap() {
        return {
            "RowRecords": Constant::forName("DataProvider::DataProviderShape::RowRecords").getValue(),
            "1": Constant::forName("DataProvider::DataProviderShape::RowRecords").getValue(),
            "HashOfLists": Constant::forName("DataProvider::DataProviderShape::HashOfLists").getValue(),
            "2": Constant::forName("DataProvider::DataProviderShape::HashOfLists").getValue(),
            "BufferColumns": Constant::forName("DataProvider::DataProviderShape::BufferColumns").getValue(),
            "3": Constant::forName("DataProvider::DataProviderShape::BufferColumns").getValue(),
            "DataFrameBlock": Constant::forName("DataProvider::DataProviderShape::DataFrameBlock").getValue(),
            "4": Constant::forName("DataProvider::DataProviderShape::DataFrameBlock").getValue(),
        };
    }

    #! Deserialize a data provider shape from the provider index
    static private:internal auto deserializeDataProviderShape(auto shape, hash<auto> shape_map) {
        if (exists shape_map{shape.toString()}) {
            return shape_map{shape.toString()};
        }
        throw "PROVIDER-INDEX-ERROR", sprintf("unknown data provider shape %y", shape);
    }

    #! Writes the index to the configured directory
    static private:internal hash<ProviderIndexInfo> writeIndex(*hash<auto> h, string type, date delta, hash<auto> summary) {
        return writeIndexText(make_yaml(h, BlockStyle), type, delta, summary);
    }

    #! Writes the given YAML index file to the configured directory atomically
    static private:internal hash<ProviderIndexInfo> writeIndexText(string yaml, string type, date delta,
            hash<auto> summary) {
        string path = getIndexPathIntern(type);
        writeFileAtomic(path, yaml);
        return <ProviderIndexInfo>{
            "path": path,
            "size": yaml.size(),
            "delta": delta,
            "summary": summary,
        };
    }

    #! Returns the path of the temporary file that a file of the index is written to before it is renamed
    /** The suffix is random, not the PID, which is external information that the calling code may not read
        (qore#9153)
    */
    private:internal static string getTempPath(string path) {
%ifdef QoreDebug
        if (*code hook = temp_path_test_hook) {
            return hook(path);
        }
%endif
        return sprintf("%s.tmp.%s.%d", path, get_random_bytes(8).toHex(), gettid());
    }

    #! Writes the given contents to the given path atomically
    /** The contents are written to a temporary file in the target directory, flushed to disk, and then renamed
        over the target path, so that the target file is never truncated or left partially written; if the process
        crashes or is killed at any point, any existing file at the target path is left untouched

        @param path the target path
        @param contents the contents to write

        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain (qore#7044)
    */
    static private writeFileAtomic(string path, data contents) {
        if (SandboxManager::isCallerRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", "the calling code may not write files, as it is restricted from the FILESYSTEM "
                "functional domain";
        }
        string tmp_path = ProviderIndexUtil::getTempPath(path);
        # ensure that the temporary file is removed if the write or the rename fails
        on_error {
            try {
                unlink(tmp_path);
            } catch (hash<ExceptionInfo> ex) {
                # ignore errors removing the temporary file; the original error must be propagated
            }
        }
        {
            File f();
            f.open2(path: tmp_path, flags: O_CREAT | O_TRUNC | O_WRONLY, mode: IndexFileMode);
            f.write(contents);
            # ensure that the data is on disk before the file is renamed over the target
            f.sync();
        }
        rename(tmp_path, path);
    }

    #! Reads the index from the configured directory
    static private:internal *hash<auto> readIndex(string type, bool quiet = False) {
        # Skip silently when the index env var is not configured — this is
        # the default in standalone deployments and tests, not an error.
        # Check the env directly to avoid tryGetIndexDir()'s WARN log.
        if (!ProviderIndexUtil::hasConfiguredIndexDirIntern()) {
            return;
        }
        *string path;
        try {
            path = getIndexPathIntern(type);
            if (type == "data") {
                # the canonical index file is parsed in full, which takes several times its size in memory
                int max = getMaxCanonicalIndexSizeIntern();
                *hash<StatInfo> info = statIndexFile(path);
                if (info && info.size > max) {
                    throw "PROVIDER-INDEX-TOO-LARGE", sprintf("the canonical data provider index %y is %d bytes, "
                        "which is larger than the limit of %d bytes (set with the %s environment variable); it is "
                        "not read", path, info.size, max, ProviderIndexMaxCanonicalSizeEnvVar);
                }
            }
            *hash<auto> rv = parse_yaml(readIndexFileText(path));
            if (type == "data") {
                clearIndexReadError();
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            if (IndexStopErrors{ex.err}) {
                # the caller was stopped or reached a limit of its own: that says nothing about the index
                rethrow;
            }
            # an index that has not been created yet is not an error; anything else (ex: a permissions
            # problem or a corrupt file) is recorded so that callers can detect the degraded state
            bool missing = ex.arg == ENOENT;
            if (type == "data") {
                if (missing) {
                    clearIndexReadError();
                } else {
                    recordIndexReadError(sprintf("%s: %s", ex.err, ex.desc));
                }
            }
            if (!quiet) {
                if (missing) {
                    # the normal state before the first write; reporting it as an error would make every
                    # fresh deployment look broken
                    logDiagnostic(LoggerLevel::LevelInfo, "No %s provider index at %y yet", type, path ?? "<unknown>");
                } else {
                    # the file is named because without it neither a permissions problem nor a corrupt file
                    # can be acted on
                    addDiagnostic(ProviderIndexDiagnosticReason::IndexReadFailed);
                    logDiagnostic(LoggerLevel::LevelError, "Ignoring error reading the %s provider index %y: %s: %s",
                        type, path ?? "<unknown>", ex.err, ex.desc);
                }
            }
        }
    }

%ifdef QoreDebug
    #! Sets a hook that the capability that reads the index for sandboxed code calls before it opens an index file
    /** For tests (debug builds only): the hook is called with the path of an index file after the file was checked
        and before it is opened

        @param hook the hook, or @ref NOTHING to remove it

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL, or a sandbox
        governs it
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information: the hook gets the paths of
        the index files and decides whether sandboxed code reads the published index (see
        @ref providerindexutil_published_index)
    */
    static setIndexFileOpenTestHook(*code hook) [dom=PROCESS_CONTROL] {
        # the index and its configuration are process-wide (qore#6747); the hook gets the paths of the index files
        # and can hide the published index from sandboxed readers (qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::setIndexFileOpenTestHook",
            "set the test hook of");
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set an index test hook from a context with restricted process control";
        }
        # test hooks are for trusted test code only: also not for the code of a Program that sandboxed code created,
        # which no sandbox governs, nor for code that acts for sandboxed code, nor for a hook from a sandboxed Program
        # (qore#7939, qore#6948)
        if (!SandboxManager::isProcessWideRegistrationAllowed()
                || !SandboxManager::isProcessWideRegistrationAllowedFor(hook)) {
            throw "PERMISSION-DENIED", "sandboxed code or values carrying sandbox provenance cannot be used with "
                "the index test hooks";
        }
        index_file_open_test_hook = hook;
    }

    #! Sets a hook that gives the path of the temporary file that a file of the index is written to
    /** For tests (debug builds only): the hook is called with the path of the index file that is written and returns
        the path of its temporary file, which is otherwise random (a test can then make the write fail)

        @param hook the hook, or @ref NOTHING to remove it

        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL, or a sandbox
        governs it
    */
    static setTempPathTestHook(*code<string(string)> hook) [dom=PROCESS_CONTROL] {
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::setTempPathTestHook",
            "set the test hook of");
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set an index test hook from a context with restricted process control";
        }
        # test hooks are for trusted test code only (qore#7939)
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            throw "PERMISSION-DENIED", "code that a sandbox governs cannot use the index test hooks";
        }
        temp_path_test_hook = hook;
    }
%endif

    #! Creates the capability that makes what the module keeps for every caller as library code
    /** The index is read when it is first needed, for whatever code needs it, and what is made from it is kept for the
        whole process.  Objects belong to the sandbox of the code that they are made for, and the limits and
        interrupts of that sandbox end the work of its code: without the capability, metadata restored for the first
        caller could not be used in a trusted build of another isolation domain, and a caller that was interrupted
        left metadata out for the whole process, or other threads waiting for it (qore#10220).

        Called when the module is loaded; the method is called by name, so that the module can be loaded by any Program

        @return the capability, or @ref NOTHING if it cannot be created (see initIndexFileReader())
    */
    private:internal static *code initSharedBuild() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall", \ProviderIndexUtil::sharedOp());
        } catch (hash<ExceptionInfo> ex) {
            # no capability: the metadata is restored by the code that needs it
        }
    }

    #! Performs an operation of sharedOp() as library code, if possible
    private:internal static auto runSharedBuild(string op, *hash<auto> data) {
        return shared_build
            ? call_function(shared_build, op, data)
            : ProviderIndexUtil::sharedOp(op, data);
    }

    #! Performs an operation that makes or changes what the module keeps for every caller; see initSharedBuild()
    /** The operations complete also in a cancelled thread, so that no other thread waits for good for their result.
        They get only what the module read from the index, and do not wait for another caller: their own
        caller could not end such a wait (see restoreShared()).

        @param op the operation:
        - \c "claim-index": claims the reading of the index for the calling thread; returns an object that releases
          the claim when it is destroyed, or @ref nothing if another thread reads the index or has read it
        - \c "install-index": makes the index read the index of the process
        - \c "claim-metadata": as \c "claim-index" for the serialized metadata of the index with the given generation
        - \c "install-metadata": keeps serialized metadata
        - \c "type-table": returns the type description tables of a metadata cache chunk
        - \c "context": creates the shared deserialization context; returns @ref True if another thread is creating it
        - \c "app", \c "actions", \c "action", \c "all-apps", \c "all-actions": restore serialized metadata of the
          index with the given generation; return @ref True if another thread is restoring it
        - \c "summaries": returns the typed action summaries of serialized ones
        @param data the arguments of the operation

        @throw PROVIDER-INDEX-ERROR the operation is unknown, or the metadata is not valid
    */
    private:internal static auto sharedOp(string op, *hash<auto> data) {
        return defer_thread_cancel(auto sub () {
            switch (op) {
                case "claim-index":
                    return claimIndex();
                case "install-index":
                    AutoLock al(m);
                    installIndexState(data.state);
                    return;
                case "claim-metadata":
                    return claimMetadata(data.generation);
                case "install-metadata":
                    installRawMetadata(data.result, data.keep, data.app);
                    return;
                case "type-table":
                    # the data can come from a caller: a class derived from this one can give a metadata cache chunk of
                    # its own, so nothing of it is kept for the process, and the constructor only stores it
                    return new IndexedTypeTable(data.types, data.fields, data.type_graph);
                case "context":
                    return initMetadataContext();
                case "app":
                    return restoreAppMetadata(data.generation, data.app);
                case "actions":
                    return restoreActionMetadata(data.generation, data.app);
                case "action":
                    return restoreSingleActionMetadata(data.generation, data.app, data.action);
                case "all-apps":
                    return restoreAllAppMetadata(data.generation);
                case "all-actions":
                    return restoreAllActionMetadata(data.generation);
                case "summaries":
                    return castActionSummaries(data ?? {}, getMetadataContext());
            }
            throw "PROVIDER-INDEX-ERROR", sprintf("unknown operation %y", op);
        });
    }

    #! Claims the reading of the index for the calling thread; see sharedOp()
    private:internal static *IndexReadClaim claimIndex() {
        # made first, without the lock: nothing is claimed if it cannot be made
        IndexReadClaim claim(m, nothing sub () {
            initializing = False;
            remove initializing_tid;
            init_cond.broadcast();
        });
        hash<DataProviderIndexInfo> empty = createEmptyDataProviderIndex();
        int tid = gettid();
        {
            AutoLock al(m);
            if (initialized || initializing) {
                return;
            }
            claim.activate();
            index = empty;
            initializing_tid = tid;
            initializing = True;
        }
        return claim;
    }

    #! Claims the reading of the serialized metadata of the index for the calling thread; see sharedOp()
    private:internal static *IndexReadClaim claimMetadata(int gen) {
        # made first, without the lock: nothing is claimed if it cannot be made
        IndexReadClaim claim(m, nothing sub () {
            raw_metadata_loading = False;
            remove raw_metadata_loading_tid;
            metadata_init_cond.broadcast();
        });
        int tid = gettid();
        {
            AutoLock al(m);
            if (gen != index_generation || raw_metadata_loading) {
                return;
            }
            claim.activate();
            raw_metadata_loading_tid = tid;
            raw_metadata_loading = True;
        }
        return claim;
    }

    #! Returns the shared deserialization context, or one for the calling code if none is kept
    private:internal static hash<MetadataDeserializeContext> getMetadataContext() {
        return metadata_context ?? createMetadataDeserializeContext();
    }

    #! Creates the capability that reads the files of the configured index for code that a sandbox governs
    /** The index is the module's configuration, published in the directory that the process configured (with the
        @ref ProviderIndexEnvVar environment variable), and what is read from it is the index of the whole process:
        code that a sandbox governs reads it with the module's access, so that a sandbox that refuses its code file
        system access neither hides the index from that code nor leaves an empty index for the process when that
        code reads it first.  The capability reads only the configured index directory and the index files in it
        (see isConfiguredIndexPath()), and follows no symbolic link (see indexFileOp()); the sandbox still governs
        every other file access, including an index directory that the caller names itself.  Only the files' data is
        read with it: the index is parsed by the caller's code, and its metadata is restored by library code (see
        initSharedBuild()).

        Called when the module is loaded, in the context of the code loading it.  The capability can only be created
        by code that no sandbox governs and that may use the \c UNCONTROLLED_API domain (the module calls the method
        by name, so that it can be loaded by any Program): from the module path, the module is initialized with no
        sandbox provenance, also when sandboxed code loads it first.  When it is loaded first by code restricted with
        @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS", or by sandboxed code by path, there is no
        capability: a sandboxed reader then reads the index with its own access, and a read that fails is not kept
        for the process (see checkDataIndex()).

        @return the capability, or @ref NOTHING if it cannot be created
    */
    private:internal static *code initIndexFileReader() {
        try {
            return call_static_method("SandboxManager", "createSystemPolicyCall",
                \ProviderIndexUtil::indexFileOp());
        } catch (hash<ExceptionInfo> ex) {
            # no capability: sandboxed readers read the index with their own access
        }
    }

    #! Performs a file operation on the configured index directory or an index file in it; see initIndexFileReader()
    /** Symbolic links are not followed: the configured index directory and the index file must not be symbolic
        links, and the file read must be a regular file, the same file that was checked before it was opened.

        @param op \c "stat" (returns the file's @ref Qore::StatInfo "StatInfo" or @ref NOTHING if it does not exist),
        \c "binary" (returns its contents as binary data), or \c "text" (returns its contents as a string)
        @param path the path of the configured index directory, or of an index file in it

        @throw PROVIDER-INDEX-ERROR the path is not the configured index directory or an index file in it, the
        directory or the file is a symbolic link, the file is not a regular file or was replaced while it was
        opened, or the operation is unknown
        @throw FILE-OPEN2-ERROR the file does not exist (with \c ENOENT as the exception argument)
    */
    private:internal static auto indexFileOp(string op, string path) {
        if (op != "stat" && op != "binary" && op != "text") {
            throw "PROVIDER-INDEX-ERROR", sprintf("unknown index file operation %y", op);
        }
        # the capability's arguments are given by its caller: they are checked here
        *string name = ProviderIndexUtil::getConfiguredIndexName(path);
        if (!exists name) {
            throw "PROVIDER-INDEX-ERROR", sprintf("%y is not the configured data provider index directory or a file "
                "of its index", path);
        }
        string dir = ProviderIndexUtil::getConfiguredIndexDir();
        *hash<StatInfo> dir_info = hlstat(dir);
        if (dir_info.type == "SYMBOLIC-LINK") {
            throw "PROVIDER-INDEX-ERROR", sprintf("the configured data provider index directory %y is a symbolic "
                "link; it is not read for code that a sandbox governs", dir);
        }
        if (name == "") {
            if (op != "stat") {
                throw "PROVIDER-INDEX-ERROR", sprintf("%y is a directory", path);
            }
            return dir_info;
        }
        if (!dir_info) {
            if (op == "stat") {
                return;
            }
            throw "FILE-OPEN2-ERROR", sprintf("%y: no such file or directory", path), ENOENT;
        }
        # the file is accessed in the directory as it resolves now, so that it is the file checked below
        string file = realpath(dir) + DirSep + name;
        *hash<StatInfo> info = hlstat(file);
        if (info.type == "SYMBOLIC-LINK") {
            throw "PROVIDER-INDEX-ERROR", sprintf("the data provider index file %y is a symbolic link; it is not read "
                "for code that a sandbox governs", path);
        }
        if (op == "stat") {
            return info;
        }
        if (!info) {
            throw "FILE-OPEN2-ERROR", sprintf("%y: no such file or directory", path), ENOENT;
        }
        if (info.type != "REGULAR") {
            throw "PROVIDER-INDEX-ERROR", sprintf("the data provider index file %y is not a regular file (type %y); "
                "it is not read for code that a sandbox governs", path, info.type);
        }
%ifdef QoreDebug
        if (*code hook = index_file_open_test_hook) {
            hook(file);
        }
%endif
        ReadOnlyFile f(file);
        # the file opened must be the regular file checked above, not one that replaced it since
        hash<StatInfo> opened = f.hstat();
        if (opened.type != "REGULAR" || opened.dev != info.dev || opened.inode != info.inode) {
            throw "PROVIDER-INDEX-ERROR", sprintf("the data provider index file %y was replaced while it was "
                "opened; it is not read for code that a sandbox governs", path);
        }
        if (op == "binary") {
            return f.readBinary(-1) ?? binary();
        }
        return f.read(-1) ?? "";
    }

    #! Returns @ref True if a provider index directory is configured for the process
    /** Reflects the exact same configuration read by @ref ProviderIndexUtil (startup @ref ProviderIndexEnvVar or a
        directory configured via @ref setEnvironmentVariable()), without the directory path (qore#8930).

        Whether the environment configures the index is information about the host, which code restricted from
        external information may not read (see @ref providerindexutil_external_info); the \c DataProvider module's
        code, which decides with it how to look up apps and actions for any caller, is told

        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information, and is not the code of
        the \c DataProvider module

        @since %ProviderIndexUtil 1.2
    */
    static bool hasConfiguredIndexDir() {
        if (!SandboxManager::isImmediateCallerModule("DataProvider")) {
            ProviderIndexUtil::checkExternalInfo("hasConfiguredIndexDir");
        }
        return configured_index_dir.val();
    }

    #! Returns @ref True if a provider index directory is configured for the process, for the module's own code
    private:internal static bool hasConfiguredIndexDirIntern() {
        return configured_index_dir.val();
    }

    #! Returns the configured index directory, normalized, or @ref NOTHING if none is configured
    /** Decided from the configuration alone, without any file system access
    */
    private:internal static *string getConfiguredIndexDir() {
        if (!ProviderIndexUtil::hasConfiguredIndexDirIntern()) {
            return;
        }
        string dir = configured_index_dir;
        dir =~ s/[\/\\]+$//;
        return normalize_dir(dir);
    }

    #! Returns the name of the index file that the path names directly in the configured index directory
    /** Decided from the path alone, without any file system access

        @return the file name, an empty string if the path is the configured index directory itself, or
        @ref NOTHING if it is neither
    */
    private:internal static *string getConfiguredIndexName(string path) {
        *string dir = ProviderIndexUtil::getConfiguredIndexDir();
        if (!exists dir) {
            return;
        }
        if (path == dir) {
            return "";
        }
        string prefix = dir + DirSep;
        if (!path.equalPartial(prefix)) {
            return;
        }
        # a file name of the index, with no directory separator
        string name = path.substr(prefix.length());
        if (name =~ /^qore-[-A-Za-z0-9_.]+\.(yaml|msgpack)$/) {
            return name;
        }
    }

    #! Returns @ref True if the path is the configured index directory, or an index file directly in it
    /** Decided from the path alone, without any file system access
    */
    private:internal static bool isConfiguredIndexPath(string path) {
        return exists ProviderIndexUtil::getConfiguredIndexName(path);
    }

    #! Returns the capability if a file access to the given path uses the module's access instead of the caller's
    private:internal static *code getIndexFileReader(string path) {
        if (index_file_reader && SandboxManager::isSandboxed() && ProviderIndexUtil::isConfiguredIndexPath(path)) {
            return index_file_reader;
        }
    }

    #! Returns the status of a file of the configured index, as hstat() does; see initIndexFileReader()
    static private:internal *hash<StatInfo> statIndexFile(string path) {
        if (*code reader = ProviderIndexUtil::getIndexFileReader(path)) {
            return reader("stat", path);
        }
        return hstat(path);
    }

    #! Returns the contents of a file of the configured index as binary data; see initIndexFileReader()
    static private:internal binary readIndexFileBinary(string path) {
        if (*code reader = ProviderIndexUtil::getIndexFileReader(path)) {
            return reader("binary", path);
        }
        return ReadOnlyFile::readBinaryFile(path);
    }

    #! Returns the contents of a file of the configured index as a string; see initIndexFileReader()
    static private:internal string readIndexFileText(string path) {
        if (*code reader = ProviderIndexUtil::getIndexFileReader(path)) {
            return reader("text", path);
        }
        return File::readTextFile(path);
    }

    #! Returns the index path for the given type
    /** @param type the type of the index file (ex: \c "data", \c "routing")
        @param dir the index directory; if not given, the configured index directory

        @return the path of the index file

        @throw INVALID-FUNCTION-ACCESS \a dir is not given and the calling code may not read external information
        (see @ref providerindexutil_external_info)
        @throw PROVIDER-INDEX-ERROR \a dir is not given and the index directory is not configured, or it cannot be
        created, or it is not a directory
    */
    static string getIndexPath(string type, *string dir) {
        if (!exists dir) {
            ProviderIndexUtil::checkExternalInfo("getIndexPath");
        }
        return getIndexPathIntern(type, dir);
    }

    #! Returns the index path for the given type, for the module's own use; see getIndexPath()
    static private:internal string getIndexPathIntern(string type, *string dir) {
        return sprintf("%s%sqore-%s-index.yaml", dir ?? tryGetIndexDirIntern(True), DirSep, type);
    }

    #! Raises \c INVALID-FUNCTION-ACCESS if the calling code may not read external information
    /** The configured index directory, the paths under it, the user and group IDs of the process and the values of
        the environment variables of the index are information about the host (qore#7597)

        @param method the name of the public method that is called
    */
    static private:internal checkExternalInfo(string method) {
        if (!SandboxManager::callerMayReadExternalInfo()) {
            throw "INVALID-FUNCTION-ACCESS", sprintf("ProviderIndexUtil::%s(): the result names the host's data "
                "provider index directory or the environment of the index, which the calling code may not read "
                "(PO_NO_EXTERNAL_INFO)", method);
        }
    }

    #! Returns the text of an error for the calling code
    /** @param full the text with the index directory, the paths under it or the IDs of the process
        @param generic the text for code that may not read external information, without them

        @return \a full if the calling code may read external information, otherwise \a generic (qore#7597)
    */
    static private:internal string getCallerText(string full, string generic) {
        return SandboxManager::callerMayReadExternalInfo() ? full : generic;
    }

    #! Returns an error reading the index, as given to the calling code
    /** @param err the error, as \c "<code>: <description>"

        @return the error; for code that may not read external information, the error code with a description
        without the paths of the index files (qore#7597)
    */
    static private:internal *string getCallerIndexError(*string err) {
        if (!exists err || SandboxManager::callerMayReadExternalInfo()) {
            return err;
        }
        *string code = (err =~ x/^([-A-Z0-9_]+): /)[0];
        return sprintf("%s: the data provider index cannot be read; the description of the error names the host's "
            "index files, so it is given only to code that may read external information",
            code ?? "PROVIDER-INDEX-ERROR");
    }

    #! Returns the path of a metadata cache manifest
    /** @param sha256 the digest of the manifest
        @param version the metadata cache version; the manifest of a version before 5 has a fixed name
        @param dir the index directory; if not given, the configured index directory
    */
    static private:internal string getMetadataCachePath(string sha256, int version = MetadataCacheVersion, *string dir) {
        if (version < 5) {
            return sprintf("%s%sqore-data-index.msgpack", dir ?? tryGetIndexDirIntern(True), DirSep);
        }
        return sprintf("%s%sqore-data-index-manifest-%s.msgpack", dir ?? tryGetIndexDirIntern(True), DirSep, sha256);
    }

    #! Returns the path of an app-specific metadata cache chunk
    /** @param app the app name
        @param sha256 the digest of the chunk
        @param version the metadata cache version; the chunk of a version before 5 is named after the digest of its
        app's name instead of its own
        @param dir the index directory; if not given, the configured index directory
    */
    static private:internal string getMetadataCacheChunkPath(string app, string sha256, int version = MetadataCacheVersion,
            *string dir) {
        return sprintf("%s%sqore-data-index-%s.msgpack", dir ?? tryGetIndexDirIntern(True), DirSep,
            version < 5 ? digest("sha256", app).toHex() : sha256);
    }

    #! Sets the configured index directory: the environment variable (@ref ProviderIndexEnvVar)
    /** @param dir the index directory; the process reads the index published there

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information; see
        @ref providerindexutil_published_index
    */
    static setEnvironmentVariable(string dir) [dom=PROCESS_CONTROL,FILESYSTEM] {
        # the index and its configuration are process-wide (qore#6747, qore#7611)
        ProviderIndexUtil::checkPublishedIndexChange("ProviderIndexUtil::setEnvironmentVariable",
            "set the index directory of");
        setenv(ProviderIndexEnvVar, dir);
        ENV{ProviderIndexEnvVar} = dir;
        configured_index_dir = dir;
    }

    #! Try to get the index directory from the environment variable
    /** @param throw_exception if @ref True then errors result in a \c PROVIDER-INDEX-ERROR exception, otherwise
        they are logged as warnings and @ref nothing is returned
        @param for_write if @ref True then the directory is also verified to be readable, writable, and traversable
        by the current user; this must be used before any index files are written, so that a permissions problem
        results in an immediate and actionable error instead of a failure after the index has been built

        @return the index directory

        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information (see
        @ref providerindexutil_external_info)
        @throw PROVIDER-INDEX-ERROR \a throw_exception is @ref True and the environment variable is not set, or the
        directory cannot be created, or it is not a directory, or, with \a for_write, it is not readable, writable,
        and traversable by the current user
    */
    static *string tryGetIndexDir(*bool throw_exception, *bool for_write) {
        ProviderIndexUtil::checkExternalInfo("tryGetIndexDir");
        return tryGetIndexDirIntern(throw_exception, for_write);
    }

    #! Returns the index directory after verifying that index files can be written to it
    /** @return the index directory

        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information (see
        @ref providerindexutil_external_info)
        @throw PROVIDER-INDEX-ERROR the environment variable is not set, or the directory cannot be created, or the
        directory is not readable, writable, and traversable by the current user
    */
    static string getWritableIndexDir() {
        ProviderIndexUtil::checkExternalInfo("getWritableIndexDir");
        return tryGetIndexDirIntern(True, True);
    }

    #! Verifies that index files can be written to the configured index directory, as before an index is built
    /** For the code that builds an index (\c ProviderIndex), after it checked that the caller may replace the
        published index (see checkPublishedIndexChange()); unlike @ref getWritableIndexDir(), it returns nothing,
        and the text of its errors names neither the directory nor the IDs of the process for code that may not read
        external information (qore#7597)

        @throw PROVIDER-INDEX-ERROR the environment variable is not set, or the directory cannot be created, or the
        directory is not readable, writable, and traversable by the current user
    */
    static private checkWritableIndexDir() {
        tryGetIndexDirIntern(True, True);
    }

    #! Returns the index directory from the environment variable, for the module's own use; see tryGetIndexDir()
    /** It serves every caller: the text of an error raised to code that may not read external information names
        neither the directory nor the IDs of the process (qore#7597); the warnings logged are the module's own
        diagnostics, which go to the process-wide logger, which only code that may read external information can set
        or get (see setGlobalLogger()), or to stderr without one
    */
    static private:internal *string tryGetIndexDirIntern(*bool throw_exception, *bool for_write) {
        if (!ProviderIndexUtil::hasConfiguredIndexDirIntern()) {
            string err = sprintf("Environment variable %y is not set; provider index APIs cannot be used",
                ProviderIndexEnvVar);
            if (throw_exception) {
                throw "PROVIDER-INDEX-ERROR", err;
            }
            addDiagnostic(ProviderIndexDiagnosticReason::IndexDirNotConfigured);
            logDiagnostic(LoggerLevel::LevelWarn, "%s", err);
            return;
        }
        string dir = configured_index_dir;
        dir =~ s/[\/\\]+$//;
        dir = normalize_dir(dir);
        *hash<StatInfo> info = statIndexFile(dir);
        if (!info) {
            try {
                # NOTE: the directory must be created with the execute bit set, otherwise it cannot be traversed,
                # and no index files in it can be read or written
                mkdir_ex(dir, IndexDirMode, True);
            } catch (hash<ExceptionInfo> ex) {
                if (IndexStopErrors{ex.err}) {
                    rethrow;
                }
                string err = sprintf("Cannot create provider index directory %y (from environment variable %y): "
                    "%s: %s", dir, ProviderIndexEnvVar, ex.err, ex.desc);
                if (throw_exception) {
                    throw "PROVIDER-INDEX-ERROR", getCallerText(err, sprintf("Cannot create the provider index "
                        "directory (from environment variable %y): %s", ProviderIndexEnvVar, ex.err));
                }
                addDiagnostic(ProviderIndexDiagnosticReason::IndexDirCreateFailed);
                logDiagnostic(LoggerLevel::LevelWarn, "%s", err);
                return;
            }
        } else if (info.type != "DIRECTORY") {
            string err = sprintf("Environment variable %y is pointing to %y with type %y; must be a directory",
                ProviderIndexEnvVar, dir, info.type);
            if (throw_exception) {
                throw "PROVIDER-INDEX-ERROR", getCallerText(err, sprintf("Environment variable %y is pointing to a "
                    "file with type %y; must be a directory", ProviderIndexEnvVar, info.type));
            }
            addDiagnostic(ProviderIndexDiagnosticReason::IndexDirNotDirectory);
            logDiagnostic(LoggerLevel::LevelWarn, "%s", err);
            return;
        }
        if (for_write) {
            if (*string err = checkIndexDirAccess(dir)) {
                if (throw_exception) {
                    throw "PROVIDER-INDEX-ERROR", getCallerText(err, sprintf("The provider index directory (from "
                        "environment variable %y) is not readable, writable, and traversable by the current user; "
                        "the details are given only to code that may read external information",
                        ProviderIndexEnvVar));
                }
                addDiagnostic(ProviderIndexDiagnosticReason::IndexDirNotAccessible);
                logDiagnostic(LoggerLevel::LevelWarn, "%s", err);
                return;
            }
        }
        return dir;
    }

    #! Checks that the given directory can be used for writing index files
    /** @param dir the directory to check

        @return an actionable error description if the directory cannot be used, otherwise @ref nothing; it names
        the directory and the IDs of the process, so it is only logged or given to code that may read external
        information
    */
    static private:internal *string checkIndexDirAccess(string dir) {
        # NOTE: is_writable() on a directory verifies that a file can actually be created in it, which requires
        # both the write and the execute (traverse) bits
        if (is_readable(dir) && is_writable(dir)) {
            return;
        }
        *hash<StatInfo> info = hstat(dir);
        # the IDs of the process's user are external information that the calling code may not read (qore#9153)
        string user = SandboxManager::callerMayReadExternalInfo()
            ? sprintf("the current user (uid %d, gid %d)", getuid(), getgid())
            : "the current user";
        return sprintf("Provider index directory %y (from environment variable %y) is not readable, writable, and "
            "traversable by %s; the directory has permissions %y (owner uid %d, gid %d); fix the permissions (ex: "
            "\"chmod %s %s\") and retry", dir, ProviderIndexEnvVar, user, info.perm ?? "<unknown>", info.uid ?? -1,
            info.gid ?? -1, sprintf("%o", IndexDirMode), dir);
    }

    #! Logs a message through the process-wide sink
    /** @throw PERMISSION-DENIED the caller is sandboxed or lacks terminal I/O */
    static log(Qore::Logger::LoggerLevel level, string fmt, ...) {
        logArgs(level, fmt, argv);
    }

    #! Logs a caller's message, falling back to stderr for errors
    /** @throw PERMISSION-DENIED the caller is sandboxed or lacks terminal I/O */
    static logArgs(Qore::Logger::LoggerLevel level, string fmt, *softlist<auto> args) {
        ProviderIndexUtil::checkLogAccess();
        ProviderIndexUtil::writeLogArgs(level, fmt, args);
    }

    #! Only trusted callers with terminal I/O can write their own messages to a process-wide sink
    private:internal static checkLogAccess() {
        if (!ProviderIndexUtil::mayUseGlobalLogger()) {
            throw "PERMISSION-DENIED", "the caller cannot use the process-wide provider index logger";
        }
    }

    private:internal static bool mayUseGlobalLogger() {
        return !SandboxManager::isCallerRestricted(DOM_TERMINAL_IO)
            && SandboxManager::isProcessWideRegistrationAllowed();
    }

    #! Returns the provider diagnostic sink for trusted library initialization
    /** A library keeps this call reference in a private:internal static, and uses it only for its
        diagnostic messages. The sink resolves the current logger and caller at the time of each write.
        A sandboxed or terminal-I/O-restricted caller gets NOTHING. No logger object is returned.
        The sink takes a level, a format string and its argument list.
    */
    static *code getModuleDiagnosticSink() {
        if (SandboxManager::isProcessWideRegistrationAllowed()
                && !SandboxManager::isCallerDomainDeniedAtEntry(DOM_TERMINAL_IO)) {
            return \ProviderIndexUtil::writeModuleDiagnostic();
        }
    }

    private:internal static writeModuleDiagnostic(Qore::Logger::LoggerLevel level, string fmt, *softlist<auto> args) {
        if (!ProviderIndexUtil::mayUseGlobalLogger()) {
            *int id = SandboxManager::getCallerProgramId();
            fmt = (exists id ? sprintf("[caller Program %d] ", id) : "[caller Program unknown] ") + fmt;
        }
        ProviderIndexUtil::writeLogArgs(level, fmt, args);
    }

    #! Runs code and returns the structured diagnostic records that the module reported while it ran
    /** The diagnostics are the warnings and errors of the index lookups and of the index builds that the code makes in
        the calling thread, as the module logs them, but as records with a closed @ref ProviderIndexDiagnosticReason,
        a @ref ProviderIndexDiagnosticSeverity, a short text that the module owns, and the canonical module, app and
        action that they are about when they are known (see @ref ProviderIndexDiagnosticInfo); a record never holds
        the description of an exception, a path or any other value of the environment or of a provider.  A run that
        completes with warnings only has records; the number of records is limited, and the result says how many
        different records were reported (see @ref ProviderIndexDiagnosticsInfo).

        An inspection sees only what is reported in its own thread, so inspections in different threads, at the same
        time or not, never share records.  The state of the index that a process reads once (see
        @ref providerindexutil_reload) is read by the first lookup that needs it, in whichever thread makes it, and
        what is reported while it is read is reported to that thread's inspection.  Records about the host (the index
        directory, the index files, the staging directory of a build) are only recorded for a caller that may read
        external information (see @ref providerindexutil_external_info).

        An exception that the code raises is returned in the result instead of being raised, so that the diagnostics
        of a failed run are returned too.

        @par Example:
        @code{.py}
hash<ProviderIndexInspectionInfo> inspection = ProviderIndexUtil::inspect(auto sub () {
    return ProviderIndexUtil::tryGetActionMetadata("MyApp", "my-action");
});
foreach hash<ProviderIndexDiagnosticInfo> record in (inspection.diagnostics.records) {
    printf("%s: %s: %s (app %y)\n", record.severity.toString(), record.reason.toString(), record.text, record.app);
}
        @endcode

        @param body the code to run, which can call the index APIs of the module and
        \c ProviderIndex::createDataProviderIndex()
        @param limit the maximum number of records to return, from 1 to
        @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit"

        @return the value that the code returned or the exception that it raised, and the diagnostics

        @throw INVALID-ARGUMENT \a limit is out of range

        @since ProviderIndexUtil 1.3
    */
    static hash<ProviderIndexInspectionInfo> inspect(code<auto()> body, int limit = DefaultMaxDiagnostics) {
        ProviderIndexDiagnosticScope scope(limit);
        on_exit scope.end();
        hash<ProviderIndexInspectionInfo> rv = <ProviderIndexInspectionInfo>{};
        try {
            rv.result = body();
        } catch (hash<ExceptionInfo> ex) {
            rv.exception = ex;
        }
        scope.end();
        rv.diagnostics = scope.getDiagnostics();
        return rv;
    }

    #! Returns the diagnostic reporters of the modules that index data providers, for trusted library initialization
    /** A library such as \c ProviderIndex keeps the hash in a \c private:internal static and uses the reporters only
        for the diagnostics of its own index lookups and builds.  A caller that may not register process-wide
        functionality (see @ref Qore::SandboxManager::isProcessWideRegistrationAllowed()
        "SandboxManager::isProcessWideRegistrationAllowed()") or that is restricted from any functional domain (see
        @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()"), and so sandboxed or
        restricted code, gets @ref nothing: such code cannot add records to an inspection (qore#8838).  Only the
        functional domains of @ref Qore::DomainCodeMap "DomainCodeMap" count: a parse option that is not one of them,
        such as @ref Qore::PO_NO_DEBUGGING "PO_NO_DEBUGGING", which keeps the Program from being debugged, does not
        limit what its code can do, and a Program restricted only by such options gets the reporters.

        @return @ref nothing for a sandboxed or restricted caller, otherwise a hash of call
        references with the following keys:
        - \c add: reports a diagnostic to the inspection of the current thread, if there is one, and never raises an
          exception; takes a @ref ProviderIndexDiagnosticReason and, optionally, the canonical names of the module, the
          app and the action that it is about
        - \c merge: adds the diagnostics that an index worker returned as plain data to the inspection of the current
          thread, checked as if they were reported in this thread and bounded (see @ref providerindexutil_diagnostics),
          and never raises an exception
        - \c run: takes code that returns a hash and a limit from 1 to
          @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit"; it runs the code like inspect(), but
          raises the exception that the code raises, and returns the hash with the diagnostics of the call in its
          \c diagnostics key (a @ref ProviderIndexDiagnosticsInfo hash)

        @since ProviderIndexUtil 1.3
    */
    static *hash<string, code> getIndexDiagnosticReporters() {
        # neither sandboxed code nor code restricted by its parse options from any functional domain
        if (SandboxManager::isProcessWideRegistrationAllowed()
                && !SandboxManager::isCallerRestricted(ProviderIndexUtil::AllDomains)) {
            return {
                "add": \ProviderIndexUtil::addDiagnostic(),
                "merge": \ProviderIndexUtil::mergeDiagnostics(),
                "run": \ProviderIndexUtil::runWithDiagnostics(),
            };
        }
    }

    #! Runs code that returns a hash and adds the diagnostics that the module reported while it ran to the result
    /** Unlike inspect(), an exception that the code raises is raised to the caller.  The records are also given to the
        inspection that encloses the call.  The scope of the records is ended when the call returns, so it never
        outlives the call (qore#8838).

        @throw INVALID-ARGUMENT \a limit is out of range
    */
    private:internal static hash<auto> runWithDiagnostics(code<hash<auto>()> body, int limit) {
        ProviderIndexDiagnosticScope scope(limit);
        on_exit scope.end();
        hash<auto> rv = body();
        scope.end();
        return rv + {"diagnostics": scope.getDiagnostics()};
    }

    #! Reports a diagnostic to the inspection of the current thread, if there is one; never raises an exception
    /** The text and the severity of the record are those of the reason; the identifiers are the canonical names of
        the registration that the diagnostic is about.  Other modules get it with getIndexDiagnosticReporters().
    */
    private:internal static addDiagnostic(ProviderIndexDiagnosticReason reason, *string module, *string app,
            *string action) {
        try {
            if (*ProviderIndexDiagnosticScope scope = active_diagnostic_scope) {
                # The catalog retains an output callback's owner as a module context. Resolve it only during
                # inspection, as ProviderIndex does for failuremap. A path alone never establishes an identity.
                if (reason == ProviderIndexDiagnosticReason::ActionOutputFailed && module.val()) {
                    foreach hash<auto> mod in (get_module_hash().values()) {
                        if (module == mod.path || module == mod.filename) {
                            module = mod.name;
                            break;
                        }
                    }
                }
                scope.report(reason, module, app, action);
            }
        } catch (hash<ExceptionInfo> ex) {
            # the report of a diagnostic never fails the work that it is about
        }
    }

    #! Adds the diagnostics that an index worker returned to the current inspection; never raises an exception
    /** The records are checked as if they were reported in this thread, and the records and the counts that are taken
        are bounded.  Other modules get it with getIndexDiagnosticReporters().
    */
    private:internal static mergeDiagnostics(auto diagnostics) {
        try {
            if (*ProviderIndexDiagnosticScope scope = active_diagnostic_scope) {
                scope.merge(diagnostics);
            }
        } catch (hash<ExceptionInfo> ex) {
            # the diagnostics of a worker never fail the build
        }
    }

    #! Reports the module's own diagnostic while it handles a lookup
    private:internal static logDiagnostic(Qore::Logger::LoggerLevel level, string fmt, ...) {
        ProviderIndexUtil::writeLogArgs(level, fmt, argv);
    }

    private:internal static writeLogArgs(Qore::Logger::LoggerLevel level, string fmt, *softlist<auto> args) {
        if (logger) {
            logger.logArgs(level, fmt, args);
        } else if (level.getValue() >= LoggerLevel::LevelError.getValue()) {
            # ensure errors are never silently dropped when the logger is not yet configured
            if (SandboxManager::isTerminalIoAllowed()) {
                stderr.printf("ProviderIndexUtil %s: %s\n", level.getStr(), vsprintf(fmt, args));
            }
        }
    }
}

#! The option type descriptions of an app's actions with one type table
/** An index build describes the option types of an app with one type table (see
    \c DataProvider::DataTypeGraphBuilder): each type with fields and each union type is described once in the table,
    and every reference to it is a description that gives its key in \c type_ref.  In the self-contained form, used
    in memory, each option type description that refers to the table gives it in \c type_graph, so that
    \c DataProvider::AbstractDataProviderType::get() restores the type from the description alone; the descriptions of
    an app share the table.  In the stored form, used in metadata cache chunks and in the canonical index file, the
    descriptions refer to one type table of the app, which is stored once.

    The stored type table has the types that the actions refer to, with the keys \c "1", \c "2", ... in the order in
    which the actions, by name, and their options refer to them.  The stored form therefore depends only on the
    descriptions, and not on the keys of the tables that they were described with, and descriptions of an app that
    were described with different tables, such as by two index workers, refer to one table.

    @since ProviderIndexUtil 1.2
*/
class IndexedTypeGraphForm {
    private {
        #! The type tables of the descriptions in the self-contained form, each once
        list<hash<auto>> tables = ();
        #! The position in @ref tables of the table found last
        int last_table = -1;
        #! The key of each type in the stored type table, by its table's position and its key in the table
        hash<string, string> key_map = {};
        #! The types to store: their table's position, their key in the table, and their stored key
        list<list<auto>> queue = ();
        #! The stored type table
        hash<string, hash<auto>> graph = {};
    }

    #! Returns the actions of an app in the stored form, with the type table they refer to
    /** @param actions the app's serialized actions in the self-contained form; an option type description without
        references is stored as it is

        @return \c actions: the actions, sorted by name, with every option type description in the stored form;
        \c type_graph: the stored type table, or @ref nothing if no description refers to a type table

        @throw PROVIDER-INDEX-ERROR a description refers to a type of a type table without giving the table, or to a
        type that its table does not have
    */
    static hash<auto> getStoredForm(*hash<auto> actions) {
        IndexedTypeGraphForm form();
        hash<auto> stored = {};
        foreach string name in (sort(keys (actions ?? {}))) {
            stored{name} = form.storeAction(actions{name});
        }
        hash<auto> rv = {};
        rv.actions = stored;
        if (form.graph) {
            rv.type_graph = form.graph;
        }
        return rv;
    }

    #! Returns the actions of an app in the self-contained form
    /** @param actions the app's serialized actions in the stored form
        @param type_graph the app's stored type table, if it has one

        @return the actions, in which every option type description that refers to the type table gives it in
        \c type_graph; the table is shared, not copied
    */
    static *hash<auto> getSelfContainedForm(*hash<auto> actions, *hash<auto> type_graph) {
        if (!type_graph) {
            return actions;
        }
        return map {$1.key: IndexedTypeGraphForm::attachTypeGraph($1.value, type_graph)}, actions.pairIterator();
    }

    #! Returns @ref True if the given type description refers to a type of a type table
    /** Only the description itself is searched, not the types of the table that it refers to

        @param info a type description, which may be in serialized form
    */
    static bool refersToTypeGraph(auto info) {
        if (info.typeCode() != NT_HASH) {
            return False;
        }
        if (info.hasKey("type_ref") && info.type_ref.typeCode() == NT_STRING && info.type_ref.val()) {
            return True;
        }
        if (info.hasKey("fields") && info.fields.typeCode() == NT_HASH) {
            foreach auto field in (info.fields.iterator()) {
                if (field.typeCode() == NT_HASH && field.hasKey("type")
                        && IndexedTypeGraphForm::refersToTypeGraph(field.type)) {
                    return True;
                }
            }
        }
        foreach string key in (("element_type", "default_field_type_info")) {
            if (info.hasKey(key) && IndexedTypeGraphForm::refersToTypeGraph(info{key})) {
                return True;
            }
        }
        if (info.hasKey("union_types") && info.union_types.typeCode() == NT_LIST) {
            foreach auto union_type in (info.union_types) {
                if (IndexedTypeGraphForm::refersToTypeGraph(union_type)) {
                    return True;
                }
            }
        }
        return False;
    }

    #! Adds the keys of the types of a type table that a type description refers to
    /** Only the description itself is searched, not the types of the table it refers to

        @param info a type description, which may be in serialized form
        @param refs the keys are added here, in the order in which the description refers to them
    */
    static addTypeRefs(auto info, reference<list<string>> refs) {
        if (info.typeCode() != NT_HASH) {
            return;
        }
        if (info.hasKey("type_ref") && info.type_ref.typeCode() == NT_STRING && info.type_ref.val()) {
            push refs, info.type_ref;
            return;
        }
        if (info.hasKey("fields") && info.fields.typeCode() == NT_HASH) {
            foreach auto field in (info.fields.iterator()) {
                if (field.typeCode() == NT_HASH && field.hasKey("type")) {
                    IndexedTypeGraphForm::addTypeRefs(field.type, \refs);
                }
            }
        }
        foreach string key in (("element_type", "default_field_type_info")) {
            if (info.hasKey(key)) {
                IndexedTypeGraphForm::addTypeRefs(info{key}, \refs);
            }
        }
        if (info.hasKey("union_types") && info.union_types.typeCode() == NT_LIST) {
            foreach auto union_type in (info.union_types) {
                IndexedTypeGraphForm::addTypeRefs(union_type, \refs);
            }
        }
    }

    #! Returns the given action with each option type description that refers to the type table giving it
    private static hash<auto> attachTypeGraph(hash<auto> action, hash<auto> type_graph) {
        if (!action.hasKey("options") || action.options.typeCode() != NT_HASH) {
            return action;
        }
        hash<auto> options = {};
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (i.value.typeCode() == NT_HASH && i.value.hasKey("type_info")
                    && IndexedTypeGraphForm::refersToTypeGraph(i.value.type_info)) {
                hash<auto> option = {} + i.value;
                option.type_info = ({} + i.value.type_info) + {"type_graph": type_graph};
                options{i.key} = option;
            } else {
                options{i.key} = i.value;
            }
        }
        hash<auto> rv = {} + action;
        rv.options = options;
        return rv;
    }

    #! Returns the given action in the stored form
    private hash<auto> storeAction(hash<auto> action) {
        if (!action.hasKey("options") || action.options.typeCode() != NT_HASH) {
            return action;
        }
        hash<auto> options = {};
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (i.value.typeCode() == NT_HASH && i.value.hasKey("type_info")
                    && i.value.type_info.typeCode() == NT_HASH) {
                hash<auto> option = {} + i.value;
                *hash<auto> table = i.value.type_info.hasKey("type_graph") ? i.value.type_info.type_graph : NOTHING;
                option.type_info = store(i.value.type_info, table ? getTableIndex(table) : -1);
                # the types that the description refers to are stored before the next description, so that their
                # keys are those of the order in which they are referred to
                while (queue) {
                    list<auto> item = shift queue;
                    *hash<auto> entry = tables[item[0]]{item[1]};
                    if (!entry) {
                        throw "PROVIDER-INDEX-ERROR", sprintf("a description refers to type %y, which is not in its "
                            "type table", item[1]);
                    }
                    hash<auto> stored = store(entry, item[0]);
                    # a type of a type table is identified by its key
                    if (stored.hasKey("unique_key") && stored.unique_key.val()) {
                        stored.unique_key = item[2];
                    }
                    graph{item[2]} = stored;
                }
                options{i.key} = option;
            } else {
                options{i.key} = i.value;
            }
        }
        hash<auto> rv = {} + action;
        rv.options = options;
        return rv;
    }

    #! Returns the position of the given type table in @ref tables
    /** The descriptions of an app share their table, so it is found by reference; a table that is not the same
        value as one found before is compared with it in full, and an equal table is the same table
    */
    private int getTableIndex(hash<auto> table) {
        if (last_table >= 0 && tables[last_table] === table) {
            return last_table;
        }
        for (int i = 0; i < tables.size(); ++i) {
            if (i != last_table && tables[i] === table) {
                return last_table = i;
            }
        }
        push tables, table;
        return last_table = tables.size() - 1;
    }

    #! Returns the given type description in the stored form
    /** @param info the description
        @param table the position in @ref tables of the table that the description refers to, or -1 if it gives none
    */
    private auto store(auto info, int table) {
        if (info.typeCode() != NT_HASH) {
            return info;
        }
        hash<auto> rv = {} + info;
        remove rv.type_graph;
        if (info.hasKey("type_ref") && info.type_ref.typeCode() == NT_STRING && info.type_ref.val()) {
            string key = getStoredKey(table, info.type_ref, info.name);
            rv.type_ref = key;
            # a reference has the key of the type it refers to
            if (rv.hasKey("unique_key") && rv.unique_key.val()) {
                rv.unique_key = key;
            }
            return rv;
        }
        if (info.hasKey("fields") && info.fields.typeCode() == NT_HASH) {
            hash<auto> fields = {};
            foreach hash<auto> i in (info.fields.pairIterator()) {
                if (i.value.typeCode() == NT_HASH && i.value.hasKey("type")) {
                    hash<auto> field = {} + i.value;
                    field.type = store(i.value.type, table);
                    fields{i.key} = field;
                } else {
                    fields{i.key} = i.value;
                }
            }
            rv.fields = fields;
        }
        foreach string key in (("element_type", "default_field_type_info")) {
            if (info.hasKey(key) && info{key}.typeCode() == NT_HASH) {
                rv{key} = store(info{key}, table);
            }
        }
        if (info.hasKey("union_types") && info.union_types.typeCode() == NT_LIST) {
            rv.union_types = map store($1, table), info.union_types;
        }
        return rv;
    }

    #! Returns the key in the stored type table of the given type of a type table
    private string getStoredKey(int table, string key, *string name) {
        if (table < 0) {
            throw "PROVIDER-INDEX-ERROR", sprintf("type %y refers to type %y of a type table, but its description "
                "does not give the table", name, key);
        }
        string id = table.toString() + ":" + key;
        *string rv = key_map{id};
        if (exists rv) {
            return rv;
        }
        rv = key_map{id} = (key_map.size() + 1).toString();
        push queue, (table, key, rv);
        return rv;
    }
}

%ifndef NoMsgPack
#! Builds the tables of distinct type and field descriptions of a metadata cache chunk
/** The description of a type that is reachable by more than one path, as a record type that other record types
    refer to, repeats the descriptions of the types below it at each path, and the description of a recursive type
    repeats them at each path to each of its truncations, so the option type descriptions of some apps are many
    times larger than the descriptions of their distinct types.  In the tables, each distinct type description and
    each distinct field description is stored once: a type description refers to its field descriptions and to its
    nested type descriptions (its element type, its union types, and its default field type), and a field
    description to its type description, by their positions in the tables.

    Nested descriptions are added before the descriptions that refer to them.  Descriptions are compared by their
    serialized form, so descriptions are only shared if they are identical.

    @see IndexedTypeTable, which restores the descriptions

    @since ProviderIndexUtil 1.2
*/
class IndexedTypeTableBuilder {
    private {
        #! Distinct type descriptions, whose nested descriptions are positions
        list<hash<auto>> types = ();
        #! Distinct field descriptions, whose type descriptions are positions
        list<hash<auto>> fields = ();
        #! The positions of the type descriptions, by serialized form
        hash<string, int> type_pos = {};
        #! The positions of the field descriptions, by serialized form
        hash<string, int> field_pos = {};
        #! The positions of the types of the app's type table, by key, if the chunk has one
        *hash<string, int> type_graph;
    }

    #! Returns the given serialized action with each option type description replaced by its position
    /** @param action a serialized action

        @return the action; an option's \c type_info that is not a non-empty hash is left unchanged
    */
    hash<auto> addActionTypes(hash<auto> action) {
        if (action.options.typeCode() != NT_HASH) {
            return action;
        }
        # the action, its options, and the descriptions may be typed hashes, whose members cannot be positions
        hash<auto> options = {};
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (i.value.typeCode() == NT_HASH && i.value.type_info.typeCode() == NT_HASH && i.value.type_info) {
                hash<auto> option = {} + i.value;
                option.type_info = addType(i.value.type_info);
                options{i.key} = option;
            } else {
                options{i.key} = i.value;
            }
        }
        hash<auto> rv = {} + action;
        rv.options = options;
        return rv;
    }

    #! Adds the type table that the option type descriptions of the app refer to
    /** @param graph the type table in the stored form (see @ref IndexedTypeGraphForm)
    */
    addTypeGraph(hash<auto> graph) {
        type_graph = map {$1.key: addType($1.value)}, graph.pairIterator();
    }

    #! Returns the tables as stored in a metadata cache chunk
    /** @return a hash with \c types and \c fields keys, and a \c type_graph key giving the position of each type of
        the app's type table by key if the chunk has one
    */
    hash<auto> getTables() {
        # members are assigned one at a time, since a hash literal would be typed by its values
        hash<auto> rv = {};
        rv.types = types;
        rv.fields = fields;
        if (exists type_graph) {
            rv.type_graph = type_graph;
        }
        return rv;
    }

    #! Adds the given type description and its nested descriptions, and returns its position
    private int addType(hash<auto> info) {
        hash<auto> node = {} + info;
        if (info.fields.typeCode() == NT_HASH) {
            hash<auto> node_fields = {};
            foreach hash<auto> i in (info.fields.pairIterator()) {
                node_fields{i.key} = i.value.typeCode() == NT_HASH ? addField(i.value) : i.value;
            }
            node.fields = node_fields;
        }
        if (info.element_type.typeCode() == NT_HASH) {
            node.element_type = addType(info.element_type);
        }
        if (info.union_types.typeCode() == NT_LIST) {
            list<auto> union_types = ();
            foreach auto union_type in (info.union_types) {
                push union_types, union_type.typeCode() == NT_HASH ? addType(union_type) : union_type;
            }
            node.union_types = union_types;
        }
        if (info.default_field_type_info.typeCode() == NT_HASH) {
            node.default_field_type_info = addType(info.default_field_type_info);
        }
        string key = msgpack_pack(node, MSGPACK_QORE_MODE).toBase64();
        *int pos = type_pos{key};
        if (exists pos) {
            return pos;
        }
        push types, node;
        return type_pos{key} = types.size() - 1;
    }

    #! Adds the given field description and its type description, and returns its position
    private int addField(hash<auto> field) {
        hash<auto> node = {} + field;
        if (field.type.typeCode() == NT_HASH) {
            node.type = addType(field.type);
        }
        string key = msgpack_pack(node, MSGPACK_QORE_MODE).toBase64();
        *int pos = field_pos{key};
        if (exists pos) {
            return pos;
        }
        push fields, node;
        return field_pos{key} = fields.size() - 1;
    }
}
%endif

#! The errors that end the work of a thread, whatever it does; not errors of the index
const IndexStopErrors = {
    "THREAD-CANCELLED": True,
    "PROGRAM-INTERRUPTED": True,
    "SANDBOX-TIMEOUT": True,
    "SANDBOX-MEMORY-LIMIT": True,
    "SANDBOX-ERROR": True,
    "STACK-LIMIT-EXCEEDED": True,
    "PARSE-STACK-LIMIT-EXCEEDED": True,
    "OUT-OF-MEMORY": True,
    "MEMORY-ALLOCATION-ERROR": True,
};

#! The claim of a thread to read or restore a part of the index for the process
/** Made by library code, whose destructors run also for code that its sandbox ends or whose thread is cancelled, so
    that the claim is always released; see ProviderIndexUtil::sharedOp()

    @since ProviderIndexUtil 1.11
*/
class IndexReadClaim {
    private:internal {
        #! the lock of what is claimed
        Mutex m;
        #! releases the claim; called with the lock held
        code<nothing()> release;
        #! set when the claim has been made
        bool active = False;
    }

    #! Creates the object; nothing is claimed yet
    /** @param m the lock of what is claimed; the calling thread must not hold it when the object is deleted
        @param release releases the claim; called with the lock held
    */
    constructor(Mutex m, code<nothing()> release) {
        self.m = m;
        self.release = release;
        # nothing can be claimed with less stack than the release needs
        defer_thread_cancel(nothing sub () {
            defer_thread_cancel(\self.end());
        });
    }

    #! Releases the claim
    /** Limits, interrupts and cancellations are deferred: a destructor alone defers no limit of a sandbox
    */
    destructor() {
        if (active) {
            defer_thread_cancel(\self.end());
        }
    }

    #! Called with the lock held, before what is claimed is marked
    activate() {
        active = True;
    }

    private:internal nothing end() {
        AutoLock al(m);
        if (active) {
            release();
        }
    }
}

#! Restores a serialized SensitiveEntriesInfo declaration, failing closed on any unreadable declaration
*hash<auto> sub deserialize_sensitive_entries(hash<auto> info, hash<MetadataDeserializeContext> ctx) {
    if (!exists info.sensitive_entries) {
        return NOTHING;
    }
    auto raw = info.sensitive_entries;
    if (raw.typeCode() != NT_HASH) {
        throw "PROVIDER-INDEX-ERROR", sprintf("invalid sensitive_entries declaration: expected hash, got %y",
            raw.type());
    }
    if (!raw.hasKey("rule") || raw.rule.typeCode() != NT_STRING || !raw.rule.val()) {
        throw "PROVIDER-INDEX-ERROR", sprintf("invalid sensitive_entries declaration: missing or invalid \"rule\" "
            "member (%y)", raw.rule);
    }
    hash<auto> overrides = {};
    if (exists raw.names) {
        if (raw.names.typeCode() != NT_LIST) {
            throw "PROVIDER-INDEX-ERROR", sprintf("invalid sensitive_entries declaration: expected list for "
                "\"names\", got %y", raw.names.type());
        }
        overrides.names = cast<list<string>>(raw.names);
    }
    if (exists raw.names_option && raw.names_option.typeCode() != NT_STRING) {
        throw "PROVIDER-INDEX-ERROR", sprintf("invalid sensitive_entries declaration: expected string for "
            "\"names_option\", got %y", raw.names_option.type());
    }
    return ctx.sensitive_entries_th.doCastWithOverrides(raw, overrides);
}

#! The tables of distinct type and field descriptions of a metadata cache chunk
/** Restores the descriptions stored by @ref IndexedTypeTableBuilder "IndexedTypeTableBuilder": each description is restored once, when it is
    first needed, and every description that refers to it shares the restored description, so restoring the option
    types of an app's actions takes time and memory in proportion to its distinct descriptions, not to the size of
    their complete descriptions.

    A description that refers to a position that is not in its table, or to itself, cannot be restored.

    @since ProviderIndexUtil 1.2
*/
class IndexedTypeTable {
    private {
        #! Distinct type descriptions, whose nested descriptions are positions
        list<auto> types;
        #! Distinct field descriptions, whose type descriptions are positions
        list<auto> fields;
        #! Restored type descriptions by position
        list<auto> restored_types = ();
        #! Restored field descriptions by position
        list<auto> restored_fields = ();
        #! Complete serialized type descriptions by position
        list<auto> expanded_types = ();
        #! Complete serialized field descriptions by position
        list<auto> expanded_fields = ();
        #! The descriptions being restored or expanded by each thread, to reject a description that refers to itself
        hash<string, bool> pending = {};
        #! The positions of the types of the app's type table, by key, if the chunk has one
        *hash<string, int> type_graph;
        #! The app's type table with complete serialized descriptions, once expanded
        *hash<auto> expanded_graph;
        #! The app's type table with DataTypeInfo hashes, once restored
        *hash<auto> restored_graph;
    }

    #! Creates the object from the tables of a metadata cache chunk
    /** @param types the type description table
        @param fields the field description table
        @param type_graph the positions in the type description table of the types of the app's type table, by key,
        if the chunk has one (see @ref IndexedTypeGraphForm)

        @throw PROVIDER-INDEX-ERROR a table is not a list, or the app's type table is not a hash of positions
    */
    constructor(auto types, auto fields, auto type_graph) {
        self.types = getTable(types, "type");
        self.fields = getTable(fields, "field");
        if (exists type_graph) {
            if (type_graph.typeCode() != NT_HASH) {
                throw "PROVIDER-INDEX-ERROR", sprintf("the type table of a metadata cache chunk must be a hash; got "
                    "%s instead", type_graph.type());
            }
            foreach hash<auto> i in (type_graph.pairIterator()) {
                if (i.value.typeCode() != NT_INT) {
                    throw "PROVIDER-INDEX-ERROR", sprintf("type %y of the type table of a metadata cache chunk must "
                        "be a position in its type description table; got %s instead", i.key, i.value.type());
                }
            }
            self.type_graph = type_graph;
        }
    }

    #! Returns @ref True if the chunk has a type table that its option type descriptions refer to
    bool hasTypeGraph() {
        return exists type_graph;
    }

    #! Returns the app's type table with complete serialized descriptions
    /** @return the type table; the descriptions are shared, not copied

        @throw PROVIDER-INDEX-ERROR a description refers to a position that is not in its table, or to itself
    */
    hash<auto> getExpandedTypeGraph() {
        if (!exists expanded_graph) {
            expanded_graph = (map {$1.key: expandType($1.value)}, type_graph.pairIterator()) ?? {};
        }
        return expanded_graph;
    }

    #! Returns the app's type table with DataTypeInfo hashes
    /** @param ctx the prepared deserialization context

        @return the type table, whose descriptions are \c DataProvider::DataTypeInfo hashes

        @throw PROVIDER-INDEX-ERROR a description refers to a position that is not in its table, or to itself
    */
    hash<auto> getRestoredTypeGraph(hash<MetadataDeserializeContext> ctx) {
        if (!exists restored_graph) {
            restored_graph = (map {$1.key: restoreType($1.value, ctx)}, type_graph.pairIterator()) ?? {};
        }
        return restored_graph;
    }

    #! Returns the given type description, stored in a chunk's tables or as a complete description, as a DataTypeInfo hash
    /** @param info a position in the type table of @a types, or a complete type description, whose nested
        descriptions may be positions in the tables of @a types
        @param ctx the prepared deserialization context
        @param types the tables of the description's chunk, if it stores its type descriptions in tables

        @return a \c DataProvider::DataTypeInfo hash

        @throw PROVIDER-INDEX-ERROR the description refers to a position without tables, or to a position that is
        not in its table, or to itself
    */
    static hash<auto> restoreTypeInfo(auto info, hash<MetadataDeserializeContext> ctx, *IndexedTypeTable types) {
        if (info.typeCode() == NT_INT) {
            if (!types) {
                throw "PROVIDER-INDEX-ERROR", sprintf("a type description refers to position %d of a type "
                    "description table, but its metadata has none", info);
            }
            return types.restoreType(info, ctx);
        }
        return castTypeInfo(info, ctx, types);
    }

    #! Returns the given plain type description as a DataTypeInfo hash, including all nested descriptions
    /** @param info the type description as stored in the index
        @param ctx the prepared deserialization context
        @param types the tables of the description's chunk, if it stores its type descriptions in tables

        @return a \c DataProvider::DataTypeInfo hash
    */
    static hash<auto> castTypeInfo(hash<auto> info, hash<MetadataDeserializeContext> ctx, *IndexedTypeTable types) {
        return ctx.type_info_th.doCastWithOverrides(info, {
            "supported_options": (exists info.supported_options
                ? ctx.type_opt_info_th.doCastValues(info.supported_options)
                : NOTHING),
            "fields": exists info.fields ? castFields(info.fields, ctx, types) : NOTHING,
            "element_type": exists info.element_type ? restoreTypeInfo(info.element_type, ctx, types) : NOTHING,
            "union_types": (exists info.union_types
                ? (map restoreTypeInfo($1, ctx, types), info.union_types)
                : NOTHING),
            "default_field_type_info": (exists info.default_field_type_info
                ? restoreTypeInfo(info.default_field_type_info, ctx, types)
                : NOTHING),
            "allowed_values": (exists info.allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), info.allowed_values
                : NOTHING),
            "element_allowed_values": (exists info.element_allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), info.element_allowed_values
                : NOTHING),
            "constraints": exists info.constraints ? ctx.constraint_info_th.doCast(info.constraints) : NOTHING,
            # a description that refers to the types of a type table can give the table
            "type_graph": (info.type_graph
                ? (map {$1.key: restoreTypeInfo($1.value, ctx, types)}, info.type_graph.pairIterator())
                : NOTHING),
        } + (info.tags.typeCode() == NT_HASH && exists info.tags.sensitive_entries
            ? {"tags": info.tags + {"sensitive_entries": deserialize_sensitive_entries(info.tags, ctx)}}
            : {}));
    }

    #! Returns the given serialized action with each option type description that is a position replaced by the complete description
    /** @param action a serialized action from a chunk that stores its type descriptions in tables

        @return the action in the serialized form of a chunk without tables; descriptions are shared, not copied, and
        a description that refers to the types of the app's type table gives the table in \c type_graph

        @throw PROVIDER-INDEX-ERROR a description refers to a position that is not in its table, or to itself
    */
    hash<auto> expandActionTypes(hash<auto> action) {
        if (action.options.typeCode() != NT_HASH) {
            return action;
        }
        hash<auto> options = {};
        foreach hash<auto> i in (action.options.pairIterator()) {
            if (i.value.typeCode() == NT_HASH && i.value.type_info.typeCode() == NT_INT) {
                hash<auto> option = {} + i.value;
                option.type_info = expandType(i.value.type_info);
                # a description that refers to the types of the app's type table gives the table
                if (type_graph && IndexedTypeGraphForm::refersToTypeGraph(option.type_info)) {
                    option.type_info += {"type_graph": getExpandedTypeGraph()};
                }
                options{i.key} = option;
            } else {
                options{i.key} = i.value;
            }
        }
        hash<auto> rv = {} + action;
        rv.options = options;
        return rv;
    }

    #! Returns the type description at the given position as a DataTypeInfo hash
    private hash<auto> restoreType(int pos, hash<MetadataDeserializeContext> ctx) {
        if (exists (auto rv = restored_types[pos])) {
            return rv;
        }
        hash<auto> node = getEntry(types, pos, "type");
        string key = sprintf("%d:rt%d", gettid(), pos);
        checkPending(key, pos, "type");
        on_exit remove pending{key};
        return restored_types[pos] = castTypeInfo(node, ctx, self);
    }

    #! Returns the field description at the given position as a DataFieldInfo hash
    private hash<auto> restoreField(int pos, hash<MetadataDeserializeContext> ctx) {
        if (exists (auto rv = restored_fields[pos])) {
            return rv;
        }
        hash<auto> node = getEntry(fields, pos, "field");
        string key = sprintf("%d:rf%d", gettid(), pos);
        checkPending(key, pos, "field");
        on_exit remove pending{key};
        return restored_fields[pos] = castFieldInfo(node, ctx, self);
    }

    #! Returns the complete serialized type description at the given position
    private hash<auto> expandType(int pos) {
        if (exists (auto rv = expanded_types[pos])) {
            return rv;
        }
        hash<auto> rv = {} + getEntry(types, pos, "type");
        string key = sprintf("%d:et%d", gettid(), pos);
        checkPending(key, pos, "type");
        on_exit remove pending{key};
        if (rv.fields.typeCode() == NT_HASH) {
            hash<auto> node_fields = {};
            foreach hash<auto> i in (rv.fields.pairIterator()) {
                node_fields{i.key} = i.value.typeCode() == NT_INT ? expandField(i.value) : i.value;
            }
            rv.fields = node_fields;
        }
        if (rv.element_type.typeCode() == NT_INT) {
            rv.element_type = expandType(rv.element_type);
        }
        if (rv.union_types.typeCode() == NT_LIST) {
            list<auto> union_types = ();
            foreach auto union_type in (rv.union_types) {
                push union_types, union_type.typeCode() == NT_INT ? expandType(union_type) : union_type;
            }
            rv.union_types = union_types;
        }
        if (rv.default_field_type_info.typeCode() == NT_INT) {
            rv.default_field_type_info = expandType(rv.default_field_type_info);
        }
        return expanded_types[pos] = rv;
    }

    #! Returns the complete serialized field description at the given position
    private hash<auto> expandField(int pos) {
        if (exists (auto rv = expanded_fields[pos])) {
            return rv;
        }
        hash<auto> rv = {} + getEntry(fields, pos, "field");
        string key = sprintf("%d:ef%d", gettid(), pos);
        checkPending(key, pos, "field");
        on_exit remove pending{key};
        if (rv.type.typeCode() == NT_INT) {
            rv.type = expandType(rv.type);
        }
        return expanded_fields[pos] = rv;
    }

    #! Returns the given field descriptions as DataFieldInfo hashes
    private static hash<auto> castFields(hash<auto> info_fields, hash<MetadataDeserializeContext> ctx,
            *IndexedTypeTable types) {
        hash<auto> rv = {};
        foreach hash<auto> i in (info_fields.pairIterator()) {
            if (i.value.typeCode() == NT_INT) {
                if (!types) {
                    throw "PROVIDER-INDEX-ERROR", sprintf("field %y refers to position %d of a field description "
                        "table, but its metadata has none", i.key, i.value);
                }
                rv{i.key} = types.restoreField(i.value, ctx);
            } else {
                rv{i.key} = castFieldInfo(i.value, ctx, types);
            }
        }
        return rv;
    }

    #! Returns the given field description as a DataFieldInfo hash
    private static hash<auto> castFieldInfo(hash<auto> field, hash<MetadataDeserializeContext> ctx,
            *IndexedTypeTable types) {
        return ctx.field_info_th.doCastWithOverrides(field, {
            "type": restoreTypeInfo(field.type, ctx, types),
            "allowed_values": (exists field.allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), field.allowed_values
                : NOTHING),
            "element_allowed_values": (exists field.element_allowed_values
                ? map cast<hash<AllowedValueInfo>>($1), field.element_allowed_values
                : NOTHING),
        } + (field.attr.typeCode() == NT_HASH && exists field.attr.sensitive_entries
            ? {"attr": field.attr + {"sensitive_entries": deserialize_sensitive_entries(field.attr, ctx)}}
            : {}));
    }

    #! Marks the given description as being restored or expanded by the current thread
    /** @throw PROVIDER-INDEX-ERROR the description is already being restored or expanded by the current thread,
        so it refers to itself
    */
    private checkPending(string key, int pos, string what) {
        if (pending{key}) {
            throw "PROVIDER-INDEX-ERROR", sprintf("%s description %d of a type description table refers to itself",
                what, pos);
        }
        pending{key} = True;
    }

    #! Returns the entry at the given position of the given table
    /** @throw PROVIDER-INDEX-ERROR the position is not in the table, or its entry is not a hash
    */
    private static hash<auto> getEntry(list<auto> table, int pos, string what) {
        if (pos < 0 || pos >= table.size() || table[pos].typeCode() != NT_HASH) {
            throw "PROVIDER-INDEX-ERROR", sprintf("a type description refers to position %d of the %s description "
                "table, which has %d description%s", pos, what, table.size(), table.size() == 1 ? "" : "s");
        }
        return table[pos];
    }

    #! Returns the given table of a metadata cache chunk
    /** @throw PROVIDER-INDEX-ERROR the table is neither a list nor missing
    */
    private static list<auto> getTable(auto table, string what) {
        switch (table.typeCode()) {
            case NT_LIST:
                return table;
            case NT_NOTHING:
                return ();
        }
        throw "PROVIDER-INDEX-ERROR", sprintf("the %s description table of a metadata cache chunk must be a list; "
            "got %s instead", what, table.type());
    }
}
}
