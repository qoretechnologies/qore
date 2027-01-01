# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ProviderIndex.qc module for indexing data providers

/*  ProviderIndex.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the ProviderIndex module
public namespace ProviderIndex {
#! Options for creating data provider indices
public hashdecl ProviderIndexCreateOptions {
    #! Load all modules from DataProvider's built-in factory map
    bool load_known_factories = True;

    #! Load factories from environment variables such as QORE_DATA_PROVIDERS
    bool load_environment = True;

    #! Load TypeScriptActionInterface to register TypeScript-backed apps
    bool load_typescript_actions = True;

    #! Optional list of application names to index; if unset, all registered apps are indexed
    *list<string> apps;

    #! Optional exact application/action inventory fragments required for a complete discovery generation
    /** @since %ProviderIndex 1.1 */
    *list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected_inventory;

    #! The maximum number of worker processes run at the same time; 0 builds the index in the calling process
    /** Worker builds require the \c process module 2.2 or later.

        With workers, the calling process loads no provider modules: each worker is a new process that loads a
        batch of the provider modules, and writes the index metadata of their apps, and the calling process merges
        the results, qualifies them, and publishes the index.  The memory used is then bounded by the largest
        batches rather than growing with the number of providers.

        Apps and actions registered only in the calling process are not indexed by a worker build.

        Workers return their results with MessagePack; if it is not available (see
        @ref ProviderIndexUtil::ProviderIndexUtil::hasMessagePack() "ProviderIndexUtil::hasMessagePack()"), a warning
        is logged and the index is built in the calling process.

        @since %ProviderIndex 1.2
    */
    int workers = 0;

    #! The command that starts a worker process, followed by its arguments
    /** The first element is the executable, which must be given as an absolute path or be found in the \c PATH; a
        relative path is only searched for in the \c PATH and is not resolved against the working directory.

        The path of the worker's batch file is appended as the last argument; the command must pass it to
        @ref ProviderIndex::ProviderIndex::runIndexWorker() "ProviderIndex::runIndexWorker()" and exit with its
        return value.  A command that loads modules that the embedding application requires to be present while
        providers are indexed must first call
        @ref ProviderIndex::ProviderIndex::prepareIndexWorker() "ProviderIndex::prepareIndexWorker()".

        Workers inherit the environment of the calling process, with the
        @ref ProviderIndexUtil::ProviderIndexBuildEnvVar "QORE_PROVIDER_INDEX_BUILD" environment variable set and
        the directory of the ProviderIndex module first in \c QORE_MODULE_DIR.

        The default runs the current Qore interpreter with
        <tt>-l ProviderIndex -e "exit(ProviderIndex::ProviderIndex::runIndexWorker(ARGV[0]));"</tt>

        @since %ProviderIndex 1.2
    */
    *list<string> worker_command;

    #! The maximum number of provider modules loaded by one worker
    /** The TypeScript app catalogue and each module named in \c QORE_DATA_PROVIDERS always have a worker of their
        own.

        @since %ProviderIndex 1.2
    */
    int worker_batch_size = 4;

    #! The maximum time in milliseconds that a worker may run before it is terminated and the build fails
    /** @since %ProviderIndex 1.2 */
    int worker_timeout_ms = 3600000;

    #! Also write the canonical index file (\c qore-data-index.yaml)
    /** The published index is its routing index and metadata cache; the canonical index file holds the complete
        index as YAML, is many times larger, and is not needed by any reader, so it is only written if this is set,
        or if the @ref ProviderIndexUtil::ProviderIndexCanonicalYamlEnvVar "QORE_PROVIDER_INDEX_CANONICAL_YAML"
        environment variable is set, or if MessagePack support is not available.  Set it while a consumer that
        requires the file, such as an earlier version of ProviderIndexUtil sharing the index directory, is in use.

        A published index can be written as YAML on demand with
        @ref ProviderIndexUtil::ProviderIndexUtil::dumpIndexYaml() "ProviderIndexUtil::dumpIndexYaml()".

        @since %ProviderIndex 1.2
    */
    bool write_canonical_yaml = False;

    #! The maximum number of diagnostic records in the \c diagnostics member of the build's result
    /** The result of the build has the warnings and errors that the build reported as structured records (see
        @ref ProviderIndexUtil::ProviderIndexDiagnosticsInfo "ProviderIndexDiagnosticsInfo"); the records that do not
        fit are counted in its \c total.  The value is from 1 to
        @ref ProviderIndexUtil::MaxDiagnosticsLimit "MaxDiagnosticsLimit".

        @since %ProviderIndex 1.5
    */
    int diagnostics_limit = ProviderIndexUtil::DefaultMaxDiagnostics;
}

#! Replaces the unique keys in one type description with keys that do not depend on the process
/** Unique keys are derived from object addresses; within one description they only need to identify the same type
    or field consistently, which a recursive type description relies on to refer to an enclosing type.  Each key is
    replaced by its position in the order in which the keys first occur.  The map of keys is a member, so the walk
    passes no reference and builds no closure for each node of the description.

    A type that a description reaches by several paths is described by the same subtree on each of them (the
    description of a type is made once per description, see
    @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()"), and a
    description can reach some types by millions of paths.  A subtree is replaced once: when the subtree with the
    same unique key is found again and it is identical to the one that was replaced, the replacement is used
    again.  This is exact: every key in the subtree was mapped when it was first replaced, and a key's replacement
    never changes, so replacing it again would give the same result.  A subtree with the same key that differs,
    such as a recursive type cut at another depth, is replaced as usual.  The replacement shares the subtree, as
    the description did, so it takes the memory of the distinct subtrees rather than of every path.
*/
class ProviderIndexUniqueKeys {
    public {
        #! The hash nodes walked
        int walked = 0;
        #! The subtrees replaced by a replacement made before
        int reused = 0;
    }

    private {
        #! original key -> replacement
        hash<string, string> key_map = {};
        #! original key -> the first subtree with the key as given (\c original) and as replaced (\c result)
        hash<string, hash<auto>> subtrees = {};
        #! original key -> the times its subtree was walked
        hash<string, int> walks = {};
    }

    #! Returns the description or part of it with its unique keys replaced
    auto replace(auto value) {
        switch (value.typeCode()) {
            case NT_HASH: {
                *string subtree_key;
                if (value.hasKey("unique_key") && value.unique_key.typeCode() == NT_STRING) {
                    subtree_key = value.unique_key;
                    *hash<auto> replaced = subtrees{subtree_key};
                    if (replaced && replaced.original.fullType() == value.fullType()
                            && replaced.original === value) {
                        ++reused;
                        return replaced.result;
                    }
                    ++walks{subtree_key};
                }
                ++walked;
                auto original = value;
                foreach string key in (keys value) {
                    if (key == "unique_key" && value{key}.typeCode() == NT_STRING) {
                        string original_key = value{key};
                        *string replacement = key_map{original_key};
                        if (!exists replacement) {
                            replacement = key_map{original_key} = (key_map.size() + 1).toString();
                        }
                        value{key} = replacement;
                    } else {
                        value{key} = replace(value{key});
                    }
                }
                if (subtree_key && !subtrees{subtree_key}) {
                    subtrees{subtree_key} = {"original": original, "result": value};
                }
                return value;
            }
            case NT_LIST:
                return map replace($1), value;
        }
        return value;
    }

    #! Returns the most times that one subtree with a unique key was walked
    int getMostWalks() {
        return walks ? max(walks.values()) : 0;
    }
}

#! Compares type descriptions that refer to the types of two type tables
/** Two descriptions are equal if they describe the same types: the members of each type are compared, ignoring
    unique keys, and a reference to a type of one table corresponds to a reference to a type of the other, whose
    descriptions are compared once.  The types of one table must correspond one to one to the types of the other, so
    that two types restored from one described type, or one restored from two, are a difference.
*/
class ProviderIndexTypeGraphComparison {
    private {
        #! The type tables
        hash<string, hash<auto>> a_types;
        hash<string, hash<auto>> b_types;
        #! The key in the other table of each key of a table
        hash<string, string> a_to_b = {};
        hash<string, string> b_to_a = {};
        #! The first difference of each pair of keys compared, or @ref nothing if they are equal or being compared
        hash<string, *string> pairs = {};
    }

    #! Creates the object with the type tables of the descriptions to compare
    constructor(hash<auto> a_types, hash<auto> b_types) {
        self.a_types = a_types;
        self.b_types = b_types;
    }

    #! Returns the path of the first difference between two descriptions, if any
    *string getDifference(auto a, auto b) {
        return diff(a, b, "");
    }

    #! Returns @ref True if the value is a reference to a type of a type table
    private static bool isReference(auto info) {
        return info.typeCode() == NT_HASH && info.hasKey("type_ref") && info.type_ref.typeCode() == NT_STRING
            && info.type_ref.val();
    }

    #! Returns the path of a difference as reported
    private static string getPath(string path) {
        return path.val() ? path.substr(1) : "<root>";
    }

    #! Returns the path of the first difference between two values of the descriptions, if any
    /** @param a a value of a description that refers to the types of the first table
        @param b the corresponding value of a description that refers to the types of the second table
        @param path the path of the values, each key preceded by a dot
    */
    private *string diff(auto a, auto b, string path) {
        bool a_ref = ProviderIndexTypeGraphComparison::isReference(a);
        bool b_ref = ProviderIndexTypeGraphComparison::isReference(b);
        if (a_ref || b_ref) {
            if (!a_ref || !b_ref) {
                return ProviderIndexTypeGraphComparison::getPath(path + ".type_ref");
            }
            # the members that a reference describes besides the type it refers to
            if (*string rv = diffHash(a - ("type_ref", "unique_key"), b - ("type_ref", "unique_key"), path)) {
                return rv;
            }
            string a_key = a.type_ref;
            string b_key = b.type_ref;
            if ((a_to_b.hasKey(a_key) && a_to_b{a_key} != b_key) || (b_to_a.hasKey(b_key) && b_to_a{b_key} != a_key)) {
                return ProviderIndexTypeGraphComparison::getPath(path + ".type_ref");
            }
            string pair = a_key + "|" + b_key;
            if (pairs.hasKey(pair)) {
                # a pair being compared is equal unless a difference is found
                return pairs{pair};
            }
            a_to_b{a_key} = b_key;
            b_to_a{b_key} = a_key;
            pairs{pair} = NOTHING;
            *hash<auto> a_entry = a_types{a_key};
            *hash<auto> b_entry = b_types{b_key};
            *string rv = (a_entry && b_entry)
                ? diff(a_entry, b_entry, path)
                : ProviderIndexTypeGraphComparison::getPath(path + ".type_ref");
            if (rv) {
                pairs{pair} = rv;
            }
            return rv;
        }
        if (a.typeCode() == NT_HASH && b.typeCode() == NT_HASH) {
            return diffHash(a, b, path);
        }
        if (a.typeCode() == NT_LIST && b.typeCode() == NT_LIST && a.size() == b.size()) {
            # accepted and returned types are sets; their order is that of the hash they are the keys of
            if (path =~ /\.types_(accepted|returned)$/) {
                return sort(a) == sort(b) ? NOTHING : ProviderIndexTypeGraphComparison::getPath(path);
            }
            for (int i = 0; i < a.size(); ++i) {
                if (*string rv = diff(a[i], b[i], sprintf("%s[%d]", path, i))) {
                    return rv;
                }
            }
            return;
        }
        return a === b ? NOTHING : ProviderIndexTypeGraphComparison::getPath(path);
    }

    #! Returns the path of the first difference between the members of two hashes of the descriptions, if any
    private *string diffHash(hash<auto> a, hash<auto> b, string path) {
        foreach string key in (keys (a + b)) {
            # unique keys identify objects; the type table is that of the comparison
            if (key == "unique_key" || key == "type_graph") {
                continue;
            }
            if (*string rv = diff(a{key}, b{key}, path + "." + key)) {
                return rv;
            }
        }
    }
}

#! The option types of one app of an index build, described with one type table
/** The same type object is the type of many options, for example an app's record type is the type of the options of
    its create, update and upsert actions, and the types of some apps refer to each other by so many paths that their
    complete descriptions have millions of nodes.  The option types of an app are described with one type table
    (@ref DataProvider::DataTypeGraphBuilder "DataTypeGraphBuilder"), in which each type with fields and each union
    type is described once, so the descriptions of an app take as much as its distinct types do; each type is
    described once per app, and kept with its description, so that its identity cannot be reused by another object
    while the build runs.
*/
class ProviderIndexAppTypes {
    public {
        #! The type table of the app
        DataTypeGraphBuilder builder();

        #! The description of each option type of the app, by type identity: \c type: the type; \c type_info: its
        #! description, which refers to the types of the type table
        hash<string, hash<auto>> described = {};

        #! The identity of the type of each option, by action and option
        hash<string, hash<string, string>> option_types = {};
    }

    #! Returns the description of the type of an option, made once per type and app
    /** @param action the action name
        @param option the option name
        @param type the option type; a value that is not a type fails

        @return the description, which refers to the types of the app's type table
    */
    hash<DataTypeInfo> describe(string action, string option, auto type) {
        *string key = type instanceof AbstractDataProviderType ? get_object_unique_hash(type) : NOTHING;
        if (key && (*hash<auto> description = described{key})) {
            option_types{action}{option} = key;
            return description.type_info;
        }
        hash<DataTypeInfo> type_info = builder.add(type);
        described{key} = {
            "type": type,
            "type_info": type_info,
        };
        option_types{action}{option} = key;
        return type_info;
    }
}

#! The main API class
public class ProviderIndex inherits ProviderIndexUtil {
    public {}

    #! Reports a diagnostic to the inspection of the current thread, if there is one; never raises an exception
    private:internal static addIndexDiagnostic(ProviderIndexDiagnosticReason reason, *string module, *string app,
            *string action) {
        if (*hash<string, code> reporters = index_diagnostics) {
            reporters.add(reason, module, app, action);
        }
    }

    #! Adds the diagnostics that an index worker returned to the current inspection; never raises an exception
    private:internal static mergeIndexDiagnostics(auto diagnostics) {
        if (*hash<string, code> reporters = index_diagnostics) {
            reporters.merge(diagnostics);
        }
    }

    private:internal static reportModuleDiagnostic(LoggerLevel level, string fmt, ...) {
        if (*code sink = module_diagnostic_sink) {
            sink(level, fmt, argv);
        }
    }

    private:internal {
        #! Kept by the library; a subclass cannot obtain the host diagnostic sink.
        static *code module_diagnostic_sink = ProviderIndexUtil::getModuleDiagnosticSink();

        #! The diagnostic reporters, kept by the library: a subclass cannot report diagnostics (qore#8838)
        /** The initialization of the module is not a call by the code that loads it, so it gets them also when
            restricted or sandboxed code loads it first
        */
        static *hash<string, code> index_diagnostics = ProviderIndexUtil::getIndexDiagnosticReporters();

        #! The batch of this process, if it is an index worker
        static *hash<auto> worker_batch;

        #! Protects the running worker processes and the cancellation generation
        static Mutex worker_lock();

        #! Incremented by cancelWorkers(); a build started in an earlier generation has been cancelled
        static int cancel_generation = 0;

        #! Protects @ref unique_key_counts
        static Mutex unique_key_lock();

        #! What the replacement of the unique keys of type descriptions did in this process; see
        #! getUniqueKeyReplacementCounts()
        static hash<string, int> unique_key_counts = {
            "descriptions": 0,
            "walked": 0,
            "reused": 0,
            "most_walks": 0,
        };
%ifndef NoProcess

        #! The worker processes of the builds in progress, by batch file
        static hash<string, Process> worker_processes = {};
%endif
    }

    #! Returns what the replacement of the unique keys of type descriptions did in this process
    /** For diagnostics and tests: the work of an index build on the type descriptions of factory info shows here;
        option types are described with a type table per app, whose keys do not depend on the process.

        @return \c descriptions: the descriptions whose unique keys were replaced; \c walked: the hash nodes walked;
        \c reused: the subtrees that were found again and replaced by the replacement made before; \c most_walks:
        the most times that one subtree of a description was walked, which is 1 when every subtree that a
        description repeats is replaced once

        @since %ProviderIndex 1.4
    */
    static hash<string, int> getUniqueKeyReplacementCounts() {
        AutoLock al(unique_key_lock);
        return unique_key_counts;
    }

    #! Returns a description with its unique keys replaced, and counts the work done
    private:internal static auto replaceUniqueKeys(auto description) {
        ProviderIndexUniqueKeys replacer();
        auto rv = replacer.replace(description);
        AutoLock al(unique_key_lock);
        ++unique_key_counts.descriptions;
        unique_key_counts.walked += replacer.walked;
        unique_key_counts.reused += replacer.reused;
        int most = replacer.getMostWalks();
        if (most > unique_key_counts.most_walks) {
            unique_key_counts.most_walks = most;
        }
        return rv;
    }

    #! Stops the index worker processes of every build in progress in this process
    /** Each running worker is terminated and no further worker is started; the builds fail with
        \c PROVIDER-INDEX-CANCELLED and publish nothing.  Builds started afterwards are not affected.

        @return the number of worker processes that were terminated

        @par Example
        @code{.py}
# a builder that is asked to stop takes its workers with it
set_signal_handler(SIGTERM, sub () { ProviderIndex::cancelWorkers(); });
        @endcode

        @note Worker processes run in their own process groups, so they are not stopped by a signal sent to the
        process building the index; call this method when that process is asked to stop

        @throw PERMISSION-DENIED the calling code is restricted from running external processes (see
            @ref sandbox_caller_domains, <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    static int cancelWorkers() [dom=PROCESS_CONTROL] {
        # the workers are external processes of the host (qore#6943)
        check_caller_domain_access(DOM_EXTERNAL_PROCESS, "cancelling the index worker processes");
%ifdef NoProcess
        {
            AutoLock al(worker_lock);
            ++cancel_generation;
        }
        return 0;
%else
        list<Process> running;
        {
            AutoLock al(worker_lock);
            ++cancel_generation;
            running = map $1, worker_processes.iterator();
        }
        foreach Process p in (running) {
            try {
                p.terminate();
            } catch (hash<ExceptionInfo> ex) {
                # the worker has already exited
            }
        }
        return running.size();
%endif
    }

    #! Returns the current cancellation generation
    private:internal static int getCancelGeneration() {
        AutoLock al(worker_lock);
        return cancel_generation;
    }

    #! Returns True if builds of the given generation have been cancelled
    private:internal static bool isCancelled(int generation) {
        AutoLock al(worker_lock);
        return cancel_generation != generation;
    }

    #! Create the data provider index
    /** @param index optional seeded factory, application and scheme dependencies; logical module names are
            preferred, and explicit artifact paths must match the loaded module registry
        @param dir optional output directory; otherwise the configured provider-index directory is used
        @param opts discovery sources, optional exact application/action inventory, and optional application selection
        @return the published index path, size, elapsed generation time, and summary whose \c qualification member is
            the complete @ref DataProvider::DataProviderDiscoveryReportInfo used to authorize publication, and whose
            \c failed_apps and \c failed_actions members give the number of apps and actions that could not be
            initialized and are recorded as unavailable in the index, and whose \c diagnostics member has the
            structured warnings and errors of the build as @ref ProviderIndexUtil::ProviderIndexDiagnosticsInfo
            "ProviderIndexDiagnosticsInfo" (at most
            @ref ProviderIndexCreateOptions::diagnostics_limit "diagnostics_limit" records); a build that fails raises
            its exception, so to get the diagnostics of a failed build call it from
            @ref ProviderIndexUtil::ProviderIndexUtil::inspect() "inspect()"
        @throw PROVIDER-INDEX-MODULE-ERROR an explicit dependency has no authoritative loaded module identity
        @throw DATA-PROVIDER-DISCOVERY-ERROR if discovery fails other than by the failure of individual apps or actions:
            a discovery source, a factory, or a worker fails, or the catalog changes while it is indexed; the failure
            of a worker that did not finish within
            @ref ProviderIndex::ProviderIndexCreateOptions::worker_timeout_ms "worker_timeout_ms" has \c timed_out
            set in its argument
        @throw DATA-PROVIDER-DISCOVERY-STALE if registration changes after qualification
        @throw PROVIDER-INDEX-ERROR the output directory is unavailable
        @throw PROVIDER-INDEX-WORKER-ERROR a worker build was requested, but worker processes cannot be started
        @throw PROVIDER-INDEX-CANCELLED a worker build was stopped by cancelWorkers()
        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information
        @throw INVALID-ARGUMENT the \c diagnostics_limit option is out of range
            (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO"): the index that the host published can be replaced
            only by code that may read external information (see
            @ref providerindexutil_published_index)
        @note The index is built in index build mode (see
            @ref ProviderIndexUtil::ProviderIndexUtil::setBuildMode() "ProviderIndexUtil::setBuildMode()"), so the
            index being replaced is never read; when the build finishes, the next index lookup reads the new index.
        @note With @ref ProviderIndexCreateOptions::workers "workers" set, providers are loaded and indexed in
            worker processes; see @ref runIndexWorker()
        @note An app or action that cannot be initialized does not fail the build: it is recorded in the index with its
            error (see
            @ref ProviderIndexUtil::ProviderIndexUtil::getIndexedFailures() "ProviderIndexUtil::getIndexedFailures()"), and is unavailable in it, while the other apps and actions are
            indexed; an app that registered its info before failing is indexed with its info and connection scheme and
            without the actions that failed.  The failures are in the \c unavailable member of the \c qualification
            report, which is then not \c complete, and are logged; a caller that requires a complete catalog checks
            \c summary.qualification.complete (see
            @ref DataProvider::DataProviderActionCatalog::isAppDiscoveryFailure() "DataProviderActionCatalog::isAppDiscoveryFailure()")
        @note Existing explicit-path indexes remain readable. Rebuilding persists module names so the runtime
            can select source or compiled representations through its normal search path. This is a semantic
            catalog, not a binary digest or a lease over concurrently replaced module files.
        @par Example
        Rebuild after installing order-processing providers; equivalent source and AOT packaging retains the
        same dependencies, while a changed order-line action or option remains part of the new index content.
        @since %ProviderIndex 1.0

        @throw PERMISSION-DENIED worker processes are requested and the calling code is restricted from running
            external processes (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    public static hash<auto> createDataProviderIndex(hash<DataProviderIndexInfo> index = <DataProviderIndexInfo>{},
            *string dir, hash<ProviderIndexCreateOptions> opts = <ProviderIndexCreateOptions>{})
            [dom=PROCESS_CONTROL,FILESYSTEM] {
        # the index replaces the index that the host published, before anything is loaded or built (qore#7611)
        checkPublishedIndexChange("ProviderIndex::createDataProviderIndex", "replace");
        if (opts.workers > 0) {
            # the workers are external processes that run with the module's access, also a command that the caller
            # gives (qore#6943): refused before anything is changed
            check_caller_domain_access(DOM_EXTERNAL_PROCESS, "running the index worker processes");
        }

        # the diagnostics of this build, also for the inspection that encloses it, collected while the build runs
        if (opts.diagnostics_limit < 1 || opts.diagnostics_limit > ProviderIndexUtil::MaxDiagnosticsLimit) {
            throw "INVALID-ARGUMENT", sprintf("the maximum number of diagnostic records must be from 1 to %d; got "
                "%d", ProviderIndexUtil::MaxDiagnosticsLimit, opts.diagnostics_limit);
        }
        *hash<string, code> reporters = index_diagnostics;
        if (!reporters) {
            # not expected: the initialization of the module is not a call by the code that loads it, so the module
            # has the reporters whatever code loaded it
            return ProviderIndex::createDataProviderIndexIntern(index, dir, opts)
                + {"diagnostics": <ProviderIndexDiagnosticsInfo>{"limit": opts.diagnostics_limit}};
        }
        return reporters.run(hash<auto> sub () {
            return ProviderIndex::createDataProviderIndexIntern(index, dir, opts);
        }, opts.diagnostics_limit);
    }

    #! Builds the index for createDataProviderIndex(), which adds the diagnostics of the build to the result
    private:internal static hash<auto> createDataProviderIndexIntern(hash<DataProviderIndexInfo> index, *string dir,
            hash<ProviderIndexCreateOptions> opts) {
        # Includes module loading and deferred output-type warm-up, not only serialization.
        DataProviderStaticMetadataHelper static_metadata();
        date start = now_us();

        if (dir.val()) {
            setEnvironmentVariable(dir);
        }

        # check that the environment variable is set and that the index directory can be written to before
        # starting the (potentially very long) index build; any existing index is left untouched until the new
        # index has been written completely (index files are written atomically)
        checkWritableIndexDir();

        if (opts.workers > 0) {
            if (ProviderIndexUtil::hasMessagePack()) {
                return createDataProviderIndexWithWorkers(index, opts, start);
            }
            # workers return their results with MessagePack
            ProviderIndex::addIndexDiagnostic(ProviderIndexDiagnosticReason::WorkerFallbackSingleProcess);
            ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelWarn, "MessagePack support is not available; the data "
                "provider index is built in the calling process instead of with %d worker process(es)", opts.workers);
        }

        # the index being replaced is never read while its replacement is built
        bool build_mode = setBuildMode(True);
        on_exit setBuildMode(build_mode);

        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected
            = opts.expected_inventory ?? ();
        foreach string app in (opts.apps) {
            expected += <DataProviderDiscoveryExpectedIdentityInfo>{
                "app": app,
            };
        }
        *DataProviderDiscoverySession discovery
            = DataProviderActionCatalog::beginDiscovery(expected, opts.apps);
        *DataProviderQualifiedDiscovery qualification;
        on_exit if (discovery) {
            DataProviderActionCatalog::abortDiscovery(discovery);
        }
        on_exit if (qualification) {
            DataProviderActionCatalog::discardQualifiedDiscovery(
                qualification);
        }

        # make sure that all data providers are initialized immediately
        DataProvider::setOptions(DPO_DisableOnDemandInitialization | DPO_EnableOnDemandActions);

        if (opts.load_known_factories) {
            # Load all known data provider factories. A missing optional module
            # is tolerated by the legacy registration API, but not by an
            # authoritative index build that explicitly requested this set.
            foreach hash<DataProviderFactoryModuleLoadFailureInfo> failure in
                    (DataProvider::registerKnownFactoriesWithReport()) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "factory", "load-known-factory", failure.module,
                    failure.error, failure.description, failure.argument,
                    NOTHING, NOTHING, failure.module);
            }
        }

        # start with the default factory map
        index.factorymap += DataProvider::FactoryMap;

        # Read the process environment at discovery time. The global ENV
        # snapshot can legitimately lack a variable added after startup (for
        # example by an embedding host or a qualification test), while the
        # environment loader itself uses getenv(). Gating both paths on the
        # same live source prevents a silent no-op discovery attempt.
        if (opts.load_environment && getenv("QORE_DATA_PROVIDERS")) {
            # load all data providers from the QORE_DATA_PROVIDERS environment variable
            try {
                foreach hash<DataProviderEnvironmentLoadFailureInfo> failure in
                        (DataProvider::loadProvidersFromEnvironmentWithReport()) {
                    DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                        "source", failure.phase, failure.module,
                        failure.error, failure.description, failure.argument,
                        NOTHING, NOTHING, failure.module);
                }
            } catch (hash<ExceptionInfo> ex) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "source", "load-environment", "QORE_DATA_PROVIDERS",
                    ex.err, ex.desc, ex.arg);
            }

            addDataProviderFactories(\index, discovery);
        }

        if (opts.load_typescript_actions) {
            # try to load and initialize TypeScriptActionInterface manually
            tryLoadTypeScriptActionInterface(discovery);
        }

        # Option types whose descriptions do not restore an equivalent type; see checkAppTypes()
        list<hash<auto>> type_info_mismatches = ();
        int scheme_registry_revision = snapshotIndex(\index, discovery, opts.apps, \type_info_mismatches);

        # the failures of individual apps and actions are recorded in the index instead of failing the build
        hash<string, string> module_names = getModuleNames();
        try {
            qualification = DataProviderActionCatalog::sealDiscovery(discovery, True);
        } catch (hash<ExceptionInfo> ex) {
            # the failures that block the build are diagnostics of the inspection too
            if (ex.err == "DATA-PROVIDER-DISCOVERY-ERROR" && ex.arg.typeCode() == NT_HASH) {
                # the exception of the build is the one raised, whatever the report holds
                try {
                    reportBlockingDiagnostics(ex.arg.failures, module_names);
                    reportFailureMapDiagnostics(getFailureMap(
                        (map cast<hash<DataProviderDiscoveryFailureInfo>>($1), ex.arg.unavailable), module_names));
                } catch (hash<ExceptionInfo> rex) {
                }
            }
            rethrow;
        }
        discovery = NOTHING;
        hash<DataProviderDiscoveryReportInfo> qualification_report
            = normalizeDiscoveryReport(qualification.getReport());
        index.failuremap = getFailureMap(qualification_report.unavailable, module_names);
        reportFailureMapDiagnostics(index.failuremap);
        # The scheme registry and data-provider catalog hold their registration locks across the O(1) revision
        # checks and atomic file replacement, so neither can invalidate qualification between check and write (the
        # callers here are trusted: see publishStableRegistrySnapshot() for restricted callers, qore#9320).
        hash<auto> rv = ConnectionSchemeCache::publishStableRegistrySnapshot(
            scheme_registry_revision, hash<auto> sub () {
                return DataProviderActionCatalog::publishQualifiedDiscovery(
                    qualification, hash<auto> sub () {
                        return writeDataProviderIndex(index,
                            now_us() - start, {
                                "factories": index.factorymap.size(),
                                "apps": index.appmap.size(),
                                "schemes": index.schememap.size(),
                                "qualification": qualification_report,
                                "type_info_mismatches": type_info_mismatches,
                            } + getFailureSummary(index.failuremap), opts.write_canonical_yaml);
                    });
                });
        logFailures(index.failuremap);
        return rv;
    }

    #! Reports the failures that block a build to the inspection of the current thread
    /** The records have the canonical identifiers of the failure; the error and the description of the failure, which
        a provider chooses, are never in a record

        @param failures the failures that block the build
        @param module_names maps the module paths of the process to module names
    */
    private:internal static reportBlockingDiagnostics(*list<hash<auto>> failures, hash<string, string> module_names) {
        foreach hash<auto> failure in (failures) {
            ProviderIndex::addIndexDiagnostic(ProviderIndexDiagnosticReason::DiscoveryFailed,
                getFailureModule(failure.module_context, module_names), failure.app, failure.action);
        }
    }

    #! Reports the apps and actions that are recorded as unavailable to the inspection of the current thread
    /** The records have the canonical identifiers of the app or action, and a reason that tells whether the app or
        the action could not be initialized, or was expected and not registered; the error and the description of the
        failure, which a provider chooses, are never in a record

        @param failuremap the failures recorded in the index
    */
    private:internal static reportFailureMapDiagnostics(*hash<string, list<hash<auto>>> failuremap) {
        foreach list<hash<auto>> failures in ((failuremap ?? {}).iterator()) {
            foreach hash<auto> failure in (failures) {
                ProviderIndexDiagnosticReason reason;
                if (failure.phase == "expected-inventory") {
                    reason = ProviderIndexDiagnosticReason::ExpectedIdentityMissing;
                } else if (exists failure.action) {
                    reason = ProviderIndexDiagnosticReason::ActionUnavailable;
                } else {
                    reason = ProviderIndexDiagnosticReason::AppUnavailable;
                }
                ProviderIndex::addIndexDiagnostic(reason, failure.module, failure.app, failure.action);
            }
        }
    }

    #! The maximum number of failed apps and actions named in the log message of an index build
    const MaxLoggedFailures = 20;

    #! The maximum number of characters of the description of a failure named in the log message of an index build
    const MaxLoggedDescriptionLength = 200;

    #! The maximum number of characters of an app name, action name, or error code named in the log message of an index build
    /** @since %ProviderIndex 1.5 */
    const MaxLoggedNameLength = 100;

    #! The order of the failures recorded for the same app or action; the first is the cause of the others
    const FailurePhaseOrder = {
        "registration": 0,
        "publication": 1,
        "serialize-action-metadata": 2,
        "expected-inventory": 3,
    };

    #! Returns the failures of individual apps and actions to record in the index
    /** @param unavailable the failures of individual apps and actions (see
            @ref DataProvider::DataProviderActionCatalog::isAppDiscoveryFailure() "DataProviderActionCatalog::isAppDiscoveryFailure()")
        @param module_names maps the module paths of the process to module names

        @return the failures keyed by app, as
        @ref ProviderIndexUtil::ProviderIndexFailureInfo "ProviderIndexFailureInfo" records in plain hashes; each app's own failures are first, then those of its actions in action name order;
        a missing expected identity is only recorded if its app or action has no other failure, which caused it,
        and a failure reported more than once is recorded once
    */
    private:internal static hash<string, list<hash<auto>>> getFailureMap(
            *list<hash<DataProviderDiscoveryFailureInfo>> unavailable, hash<string, string> module_names) {
        # app -> action ("" for the app itself) -> failures
        hash<string, hash<string, list<hash<auto>>>> identities = {};
        foreach hash<DataProviderDiscoveryFailureInfo> failure in (unavailable) {
            string app = normalizeToUtf8(failure.app);
            *string action = exists failure.action ? normalizeToUtf8(failure.action) : NOTHING;
            hash<auto> record = {} + <ProviderIndexFailureInfo>{
                "kind": failure.kind,
                "app": app,
                "action": action,
                "phase": failure.phase,
                "error": normalizeToUtf8(failure.error),
                "description": normalizeToUtf8(failure.description),
                "module": getFailureModule(failure.module_context, module_names),
            };
            string key = action ?? "";
            if (!inlist(record, identities{app}{key})) {
                identities{app}{key} += record;
            }
        }
        hash<string, list<hash<auto>>> rv = {};
        foreach string app in (sort(keys identities)) {
            list<hash<auto>> app_failures = ();
            # the app's own failures ("") sort first
            foreach string key in (sort(keys identities{app})) {
                list<hash<auto>> records = identities{app}{key};
                if (records.size() > 1) {
                    records = map $1, records, $1.phase != "expected-inventory";
                    records = sort(records, int sub (hash<auto> l, hash<auto> r) {
                        return (FailurePhaseOrder{l.phase} ?? 99) <=> (FailurePhaseOrder{r.phase} ?? 99)
                            ?: l.error <=> r.error ?: l.description <=> r.description;
                    });
                }
                app_failures += records;
            }
            rv{app} = app_failures;
        }
        return rv;
    }

    #! Returns the module name to record for the owner of a failure
    /** @param module_context the owner's module path or name, if known
        @param module_names maps the module paths of the process to module names

        @return the owner's module name, or @ref nothing if it is not known
    */
    private:internal static *string getFailureModule(*string module_context, hash<string, string> module_names) {
        if (!module_context.val()) {
            return NOTHING;
        }
        if (module_context.encoding() == "UTF-8") {
            if (*string name = module_names{module_context}) {
                return normalizeToUtf8(name);
            }
        }
        string ctx = normalizeToUtf8(module_context);
        if (*string name = module_names{ctx}) {
            return normalizeToUtf8(name);
        }
        # a path that is not a loaded module does not identify one
        if (ctx =~ /[\/\\]/ || ctx =~ /\.(qm|qmod)$/i) {
            return NOTHING;
        }
        return ctx;
    }

    #! Returns the number of apps and actions recorded as unavailable, for the summary of an index build
    /** @param failuremap the failures recorded in the index

        @return \c failed_apps: the number of apps whose own initialization failed, and \c failed_actions: the
        number of actions that failed
    */
    private:internal static hash<auto> getFailureSummary(*hash<string, list<hash<auto>>> failuremap) {
        int apps = 0;
        int actions = 0;
        foreach list<hash<auto>> failures in ((failuremap ?? {}).iterator()) {
            if (select failures, !exists $1.action) {
                ++apps;
            }
            actions += ((map {$1.action: True}, failures, exists $1.action) ?? {}).size();
        }
        return {
            "failed_apps": apps,
            "failed_actions": actions,
        };
    }

    #! Replaces invalid UTF-8 sequences with U+FFFD while preserving valid ASCII and valid UTF-8 sequences
    /** @param raw the raw bytes to scan according to RFC 3629 / Unicode Table 3-7 UTF-8 rules

        @return a valid UTF-8 string keeping every valid ASCII and multi-byte UTF-8 sequence and replacing each
        maximal subpart of an ill-formed subsequence (including lone continuations, truncated sequences, overlong
        encodings, UTF-16 surrogates, and values above U+10FFFF) with a single \c U+FFFD
    */
    private:internal static string sanitizeInvalidUtf8Bytes(binary raw) {
        binary out = binary();
        int n = raw.size();
        int i = 0;
        while (i < n) {
            int b0 = raw[i];
            if (b0 < 0x80) {
                out += raw.substr(i, 1);
                ++i;
            } else if (b0 >= 0xc2 && b0 <= 0xdf) {
                if (i + 1 < n && (raw[i + 1] & 0xc0) == 0x80) {
                    out += raw.substr(i, 2);
                    i += 2;
                } else {
                    out += <efbfbd>;
                    ++i;
                }
            } else if (b0 >= 0xe0 && b0 <= 0xef) {
                bool b1_ok = i + 1 < n && (b0 == 0xe0
                    ? (raw[i + 1] >= 0xa0 && raw[i + 1] <= 0xbf)
                    : (b0 == 0xed
                        ? (raw[i + 1] >= 0x80 && raw[i + 1] <= 0x9f)
                        : ((raw[i + 1] & 0xc0) == 0x80)));
                if (b1_ok && i + 2 < n && (raw[i + 2] & 0xc0) == 0x80) {
                    out += raw.substr(i, 3);
                    i += 3;
                } else {
                    out += <efbfbd>;
                    # Unicode maximal subpart: a valid 2-byte prefix of a truncated 3-byte sequence is one subpart
                    i += b1_ok ? 2 : 1;
                }
            } else if (b0 >= 0xf0 && b0 <= 0xf4) {
                bool b1_ok = i + 1 < n && (b0 == 0xf0
                    ? (raw[i + 1] >= 0x90 && raw[i + 1] <= 0xbf)
                    : (b0 == 0xf4
                        ? (raw[i + 1] >= 0x80 && raw[i + 1] <= 0x8f)
                        : ((raw[i + 1] & 0xc0) == 0x80)));
                bool b2_ok = b1_ok && i + 2 < n && (raw[i + 2] & 0xc0) == 0x80;
                if (b2_ok && i + 3 < n && (raw[i + 3] & 0xc0) == 0x80) {
                    out += raw.substr(i, 4);
                    i += 4;
                } else {
                    out += <efbfbd>;
                    # Unicode maximal subpart: a valid 2- or 3-byte prefix of a truncated 4-byte sequence is one subpart
                    i += b2_ok ? 3 : (b1_ok ? 2 : 1);
                }
            } else {
                out += <efbfbd>;
                ++i;
            }
        }
        return binary_to_string(out, "UTF-8");
    }

    #! Normalizes a string to valid UTF-8 so failure records can always be serialized and logged
    /** @param text the text to normalize

        @return a valid UTF-8 string: valid UTF-8 inputs are returned unchanged, valid strings in other encodings are
        converted to UTF-8, and strings with invalid byte sequences keep valid ASCII and valid UTF-8 sequences while
        replacing each maximal subpart of an ill-formed subsequence with \c U+FFFD
    */
    private:internal static string normalizeToUtf8(*string text) {
        if (!exists text || !text.size()) {
            return "";
        }
        if (text.encoding() == "UTF-8") {
            return text.isEncodingValid() ? text : sanitizeInvalidUtf8Bytes(binary(text));
        }
        try {
            return convert_encoding(text, "UTF-8");
        } catch (hash<ExceptionInfo> ex) {
            return sanitizeInvalidUtf8Bytes(binary(text));
        }
    }

%ifdef QoreDebug
    #! Counts occupied suffixes encountered while normalizing the keys of this hash (debug builds only)
    static int dbgCountSuffixCollisions(hash<auto> value) {
        Counter collisions(0);
        normalizeHashKeys(value, False, collisions);
        return collisions.getCount();
    }
%endif

    #! Normalizes hash keys to valid UTF-8 and transforms values without renaming keys that are already valid UTF-8
    /** Keys that are already valid UTF-8 keep their exact names; keys that require UTF-8 conversion or sanitization
        are added afterwards, and any collision with an existing key is disambiguated with a \c "#N" suffix using a
        per-base next-suffix counter so repeated collisions stay amortized O(1) per key.

        @param value the input hash
        @param plain_data if @ref True, recursively transform values with toPlainData(); otherwise use
        normalizeValueStrings()

        @return a new hash with valid UTF-8 keys and transformed values
    */
%ifdef QoreDebug
    private:internal static hash<auto> normalizeHashKeys(hash<auto> value, bool plain_data,
            *Counter collisions = NOTHING) {
%else
    private:internal static hash<auto> normalizeHashKeys(hash<auto> value, bool plain_data) {
%endif
        hash<auto> rv = {};
        list<hash<auto>> deferred = ();
        # First pass: keep keys that are already valid UTF-8 unchanged so they are never renamed by an invalid key
        # appearing earlier in iteration order.
        foreach hash<auto> pair in (value.pairIterator()) {
            if (pair.key.encoding() == "UTF-8" && pair.key.isEncodingValid()) {
                rv{pair.key} = plain_data ? toPlainData(pair.value) : normalizeValueStrings(pair.value);
            } else {
                push deferred, pair;
            }
        }
        if (!deferred) {
            return rv;
        }
        # Second pass: normalize non-UTF-8 / invalid-UTF-8 keys with a per-base counter to avoid quadratic probing.
        hash<string, int> next_suffix = {};
        foreach hash<auto> pair in (deferred) {
            string base = normalizeToUtf8(pair.key);
            string key = base;
            if (rv.hasKey(key)) {
                int suffix = next_suffix{base} ?? 1;
                while (rv.hasKey(sprintf("%s#%d", base, suffix))) {
%ifdef QoreDebug
                    if (collisions) {
                        collisions.inc();
                    }
%endif
                    ++suffix;
                }
                key = sprintf("%s#%d", base, suffix);
                next_suffix{base} = suffix + 1;
            }
            rv{key} = plain_data ? toPlainData(pair.value) : normalizeValueStrings(pair.value);
        }
        return rv;
    }

    #! Normalizes strings and hash keys inside an arbitrary value to valid UTF-8 without replacing objects or call references
    /** Distinct hash keys whose raw bytes normalize to the same UTF-8 string are disambiguated with a \c "#N" suffix;
        keys that are already valid UTF-8 keep their original names.
    */
    private:internal static auto normalizeValueStrings(auto value) {
        switch (value.typeCode()) {
            case NT_HASH:
                return normalizeHashKeys(value, False);
            case NT_LIST:
                return map normalizeValueStrings($1), value;
            case NT_STRING:
                return normalizeToUtf8(value);
        }
        return value;
    }

    #! Normalizes all strings in a discovery failure record to valid UTF-8 while preserving its hashdecl type
    private:internal static hash<DataProviderDiscoveryFailureInfo> normalizeDiscoveryFailure(
            hash<DataProviderDiscoveryFailureInfo> failure) {
        return <DataProviderDiscoveryFailureInfo>{
            "generation": failure.generation,
            "kind": failure.kind,
            "phase": failure.phase,
            "identity": normalizeToUtf8(failure.identity),
            "app": exists failure.app ? normalizeToUtf8(failure.app) : NOTHING,
            "action": exists failure.action ? normalizeToUtf8(failure.action) : NOTHING,
            "error": normalizeToUtf8(failure.error),
            "description": normalizeToUtf8(failure.description),
            "argument": normalizeValueStrings(failure.argument),
            "module_context": exists failure.module_context ? normalizeToUtf8(failure.module_context) : NOTHING,
        };
    }

    #! Normalizes all strings in a discovery report to valid UTF-8 so single-process and worker summaries match
    private:internal static hash<DataProviderDiscoveryReportInfo> normalizeDiscoveryReport(
            hash<DataProviderDiscoveryReportInfo> report) {
        return <DataProviderDiscoveryReportInfo>{
            "generation": report.generation,
            "start_revision": report.start_revision,
            "sealed_revision": report.sealed_revision,
            "complete": report.complete,
            "expected": (map <DataProviderDiscoveryExpectedIdentityInfo>{
                "app": normalizeToUtf8($1.app),
                "action": exists $1.action ? normalizeToUtf8($1.action) : NOTHING,
            }, report.expected) ?? (),
            "apps": (map normalizeToUtf8($1), report.apps) ?? (),
            "actions": (map normalizeToUtf8($1), report.actions) ?? (),
            "failures": (map normalizeDiscoveryFailure($1), report.failures) ?? (),
            "unavailable": (map normalizeDiscoveryFailure($1), report.unavailable) ?? (),
        };
    }

    #! Sanitizes a value for single-line logging or CLI output of an index build and optionally caps its character length
    /** @param text the text to sanitize
        @param max_length optional maximum number of characters to keep before appending \c "..."

        @return the text on one line in valid UTF-8, with runs of Unicode control (\c Cc), format/bidi/zero-width
        (\c Cf), line-separator (\c Zl), and paragraph-separator (\c Zp) characters replaced by a single space,
        trimmed, and shortened to its first @a max_length characters followed by \c "..." if @a max_length is given
        and the result is longer

        @since %ProviderIndex 1.5
    */
    public static string formatLoggedText(*string text, *int max_length) {
        string rv = normalizeToUtf8(text);
        if (!rv.size()) {
            return "";
        }
        rv = trim(regex_subst(rv, '[\p{Cc}\p{Cf}\p{Zl}\p{Zp}]+', " ", RE_Global));
        if (exists max_length && rv.length() > max_length) {
            rv = rv.substr(0, max_length) + "...";
        }
        return rv;
    }

    #! Formats a single unavailable app/action failure for single-line warning or CLI summary output
    /** @param failure a failure hash containing \c app, optional \c action, \c error, and optional \c description

        @return a valid UTF-8 single-line entry with sanitized, capped, and \c %y-quoted app, optional action, error
        code, and non-empty description

        @since %ProviderIndex 1.5
    */
    public static string formatFailureSummaryEntry(hash<auto> failure) {
        string app = formatLoggedText(failure.app, MaxLoggedNameLength);
        string target = exists failure.action
            ? sprintf("%y/%y", app, formatLoggedText(failure.action, MaxLoggedNameLength))
            : sprintf("%y", app);
        string err = formatLoggedText(failure.error, MaxLoggedNameLength);
        string desc = getLoggedDescription(failure.description);
        return desc.val()
            ? sprintf("%s (%y: %y)", target, err, desc)
            : sprintf("%s (%y)", target, err);
    }

    #! Returns the description of a failure as named in the warning of an index build
    /** @param desc the description of the failure

        @return the description on one line in valid UTF-8, with runs of Unicode control, format/bidi, and
        line/paragraph separator characters replaced by a space, trimmed, and shortened to its first
        @ref MaxLoggedDescriptionLength characters followed by \c "..." if it is longer, or \c "" if the description
        is empty or contains only whitespace/control/format characters
    */
    private:internal static string getLoggedDescription(*string desc) {
        return formatLoggedText(desc, MaxLoggedDescriptionLength);
    }

    #! Logs the apps and actions recorded as unavailable in a published index
    /** One warning names up to @ref MaxLoggedFailures failed apps and actions with their quoted app/action names,
        error codes, and descriptions, with Unicode control, format/bidi, and line-separator characters replaced by
        spaces, names capped to @ref MaxLoggedNameLength characters and descriptions capped to
        @ref MaxLoggedDescriptionLength characters on one line, and each failure is logged in full (sanitized and
        quoted, without truncation) at debug level

        @param failuremap the failures recorded in the index
    */
    private:internal static logFailures(*hash<string, list<hash<auto>>> failuremap) {
        if (!failuremap) {
            return;
        }
        hash<auto> summary = getFailureSummary(failuremap);
        list<string> names = ();
        int count = 0;
        foreach list<hash<auto>> failures in (failuremap.iterator()) {
            foreach hash<auto> failure in (failures) {
                ++count;
                if (names.size() < MaxLoggedFailures) {
                    names += formatFailureSummaryEntry(failure);
                }
                ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelDebug,
                    "unavailable in the data provider index: [app %y]%s: %s phase %s: %y: %y",
                    formatLoggedText(failure.app),
                    exists failure.action ? "/" + sprintf("%y", formatLoggedText(failure.action)) : "",
                    failure.kind, failure.phase,
                    formatLoggedText(failure.error),
                    formatLoggedText(failure.description));
            }
        }
        ProviderIndex::addIndexDiagnostic(ProviderIndexDiagnosticReason::IndexPublishedWithFailures);
        ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelWarn, "the data provider index was published with %d app(s) and %d action(s) that could "
            "not be initialized and are unavailable in it; %d failure(s): %s%s", summary.failed_apps,
            summary.failed_actions, count, names.join(", "), count > names.size()
                ? sprintf(", and %d more", count - names.size())
                : "");
    }

    #! Materializes the loaded providers and copies the index candidate from them
    /** @param index the index to add the candidate to
        @param discovery the open discovery generation; the caller seals it
        @param app_filter optional apps to index
        @param type_info_mismatches option types whose descriptions do not restore an equivalent type are added here

        @return the connection scheme registry revision of the snapshot
    */
    private:internal static int snapshotIndex(reference<hash<DataProviderIndexInfo>> index,
            DataProviderDiscoverySession discovery, *list<string> app_filter,
            reference<list<hash<auto>>> type_info_mismatches) {
        # Finish deferred registration, output-type resolution, and scheme loading before starting the authoritative
        # snapshot. These calls are allowed to advance the revision; the second getIndexApps() below is the actual
        # checked-point read.
        list<hash<DataProviderAppInfo>> apps = getIndexApps(app_filter);
        DataProviderActionCatalog::getAllActions();
        apps = getIndexApps(app_filter);
        foreach hash<DataProviderAppInfo> app in (apps) {
            if (app.scheme) {
                ConnectionSchemeCache::getScheme(app.scheme);
            }
        }
        DataProviderActionCatalog::getAllActions();
        # Getting the actions of one app attempts its failed output-type callbacks again, so that a recovered
        # provider qualifies on this build without being registered again; a callback that still fails stays
        # retained by the catalog and is reported with its action below
        foreach hash<DataProviderAppInfo> app in (apps) {
            try {
                DataProviderActionCatalog::getActions(app.name, False);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "ACTION-OUTPUT-TYPE-ERROR") {
                    rethrow;
                }
            }
        }

        # Reading factory info can resolve types, so it is read during the warm-up, like the apps and actions; the
        # factorymap keys are complete here, only their module names are resolved below
        hash<string, hash<auto>> factory_info = getSerializableFactoryInfo(keys index.factorymap, discovery);

        # Deferred initialization can load another producer or add exact identities to an existing producer's
        # inventory. Collect only after that intentional warm-up, otherwise the build invalidates its own inventory
        # snapshot. Changes during collection or after this point must still reject publication; do not retry or
        # recollect over a failed snapshot.
        DataProviderActionCatalog::collectDiscoveryExpectedInventory(discovery);

        # The warm-up above materializes every selected pending app/action and resolves deferred output types. Mark
        # the exact revision immediately before copying the authoritative index candidate. A concurrent registration
        # (including a DataProvider factory mutation) then makes sealDiscovery() reject this attempt.
        DataProviderActionCatalog::checkpointDiscoverySnapshot(discovery);
        int scheme_registry_revision
            = ConnectionSchemeCache::getRegistryRevision();
        apps = getIndexApps(app_filter);
        hash<string, string> module_names = getModuleNames();
        index.factorymap = map {$1.key: moduleDependency($1.value, module_names)}, index.factorymap.pairIterator();
        foreach string section in (("appmap", "schememap")) {
            foreach string key in (keys index{section}) {
                index{section}{key} = map {moduleDependency($1, module_names): True}, keys index{section}{key};
            }
        }
        # every factory registered here has its info in the index, so that listing factories never loads their
        # modules; seeded info takes precedence, like the seeded module of a factory
        index.factoryinfomap = factory_info + (index.factoryinfomap ?? {});

        # Dependencies are module identities; physical registration paths remain in the live catalog.
        foreach hash<DataProviderAppInfo> app in (apps) {
            *list<string> paths = DataProviderActionCatalog::getModulePathsForApp(app.name);
            if (!paths) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "app", "publication", app.name,
                    "DATA-PROVIDER-MODULE-PATH-MISSING",
                    sprintf("data provider app %y has no module path",
                        app.name), NOTHING, app.name);
                continue;
            }
            list<string> dependencies = map moduleDependency($1, module_names), paths;
            # add to app info map
            index.appinfomap{app.name} = app;
            # add to app action info map (skip apps with no actions)
            if (*hash<string, hash<auto>> actions = getSerializableAppActions(app.name, discovery,
                    \type_info_mismatches)) {
                index.actioninfomap{app.name} = actions;
            }
            if (!index.appmap{app.name}) {
                map index.appmap{app.name}{$1} = True, dependencies;
                map ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelDebug,
                    "[app %y] Registered dependency %y", app.name, $1), dependencies;
            }
            if (app.scheme) {
                *hash<ConnectionSchemeInfo> info = ConnectionSchemeCache::getScheme(app.scheme);
                if (!info) {
                    DataProviderActionCatalog::reportDiscoveryFailure(
                        discovery, "scheme", "publication", app.scheme,
                        "DATA-PROVIDER-SCHEME-UNREGISTERED", sprintf(
                            "data provider app %y has unregistered scheme %y",
                            app.name, app.scheme), NOTHING, app.name);
                    continue;
                }
                foreach string dependency in (dependencies) {
                    map index.schememap{$1}{dependency} = True, keys info.schemes;
                    map ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelDebug,
                        "[app %y] Registered scheme %y from %y", app.name, $1, dependency), keys info.schemes;
                }
            }
        }

        int current_scheme_registry_revision
            = ConnectionSchemeCache::getRegistryRevision();
        if (current_scheme_registry_revision != scheme_registry_revision) {
            DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                "scheme", "catalog-snapshot-stale",
                "connection-scheme-registry",
                "CONNECTION-SCHEME-SNAPSHOT-STALE", sprintf(
                    "connection scheme registry changed from revision %d to %d while the authoritative snapshot "
                        "was copied", scheme_registry_revision,
                    current_scheme_registry_revision), {
                    "snapshot_revision": scheme_registry_revision,
                    "current_revision": current_scheme_registry_revision,
                });
        }

        return scheme_registry_revision;
    }

    #! Resolves exact runtime ownership; never infers a module name from an artifact filename
    private:internal static string moduleDependency(string value, hash<string, string> module_names) {
        if (exists module_names{value}) {
            return module_names{value};
        }
        # Optional known factories need not be installed. Keep their declared logical names;
        # an explicit path, however, needs a real registry record to establish its identity.
        if (!value.val() || value =~ /[\/\\\\]/ || value =~ /\.(qm|qmod)$/i) {
            throw "PROVIDER-INDEX-MODULE-ERROR", sprintf("cannot resolve indexed module dependency %y", value);
        }
        return value;
    }

    #! Get YAML-serializable hash of actions keyed by action name
    /** Output-schema resolution failures are reported as unavailable actions and retried on later builds.
        Option types are described by plain data, and output types are not indexed, so reading the index never
        requires the provider modules that define the types; dynamic type and default value callbacks are not run
        (see @ref DataProvider::DataProviderStaticMetadataHelper "DataProviderStaticMetadataHelper").

        The option types of the app are described with one type table (see ProviderIndexAppTypes); each option
        type description that refers to the types of the table gives the table in
        @ref DataProvider::DataTypeInfo::type_graph "type_graph", so that
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()" restores it from the
        description alone, and the index stores the table once (see ProviderIndexUtil).  The keys of the table do
        not depend on the process, so the same index is always written identically.
    */
    private:internal static *hash<string, hash<auto>> getSerializableAppActions(string app,
            DataProviderDiscoverySession discovery, reference<list<hash<auto>>> type_info_mismatches) {
        hash<string, hash<auto>> rv;
        # the option types of the app, described with one type table
        ProviderIndexAppTypes types();
        # the index is static metadata, so dynamic type and default value callbacks must not run
        DataProviderStaticMetadataHelper static_metadata();
        *list<hash<DataProviderActionInfo>> actions;
        try {
            actions = DataProviderActionCatalog::getActions(app, False);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "ACTION-OUTPUT-TYPE-ERROR") {
                rethrow;
            }
            # the actions whose options and output types resolved are published; the others are reported below
            actions = DataProviderActionCatalog::getActionsNoInit(app);
        }
        foreach hash<DataProviderActionInfo> action in (actions) {
            try {
                if (action.get_output_type || action.get_options) {
                    # Output types are not stored in the index, but an unresolved schema must not silently
                    # qualify as complete metadata, nor an action whose options are not known as one without options.
                    # The catalog retains the failure of a callback, which the warm-up attempted again, and the sealed
                    # discovery reports it for this action.
                    if ((map 1, DataProviderActionCatalog::getInitializationFailures((app,)),
                            $1.action == action.action)) {
                        continue;
                    }
                    throw "DATA-PROVIDER-OUTPUT-TYPE-UNAVAILABLE", sprintf("no %s for %s/%s",
                        action.get_options ? "options" : "output type", app, action.action);
                }
                # the paths of the option type descriptions already known to be plain data
                hash<string, bool> plain = {};
                hash<auto> entry = (action - ("get_dynamic_options", "get_options", "get_output_type",
                    "output_type")) + {
                    "options": getSerializableActionOptions(action, types, \plain),
                    "data_provider_info": getSerializableDataProviderInfo(action.data_provider_info),
                };
                checkPlainData(entry, "", plain);
                rv{action.action} = entry;
            } catch (hash<ExceptionInfo> ex) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery, "action", "serialize-action-metadata",
                    app + "/" + action.action, ex.err, ex.desc, ex.arg, app, action.action);
            }
        }
        return finishAppTypes(app, rv, types, discovery, \type_info_mismatches);
    }

    #! Checks the option types of an app and gives their descriptions the app's type table
    /** - the types of the type table must be plain data: an action whose option types refer to a type that is not
          is reported as a failure and left out, like an action whose option is not plain data
        - every option type description must restore an equivalent type (see checkAppTypes())
        - every option type description that refers to the types of the table gives the table in
          @ref DataProvider::DataTypeInfo::type_graph "type_graph"

        @param app the app
        @param actions the app's serialized actions, whose option type descriptions refer to the app's type table
        @param types the app's option types
        @param discovery the open discovery generation
        @param type_info_mismatches option types whose descriptions do not restore an equivalent type are added here

        @return the actions that are indexed
    */
    private:internal static *hash<string, hash<auto>> finishAppTypes(string app, *hash<string, hash<auto>> actions,
            ProviderIndexAppTypes types, DataProviderDiscoverySession discovery,
            reference<list<hash<auto>>> type_info_mismatches) {
        if (!actions) {
            return actions;
        }
        hash<string, hash<DataTypeInfo>> table = types.builder.getTypes();

        # a type of the table that is not plain data cannot be indexed, nor can any action whose option types refer
        # to it
        hash<string, string> not_plain = {};
        foreach hash<auto> i in (table.pairIterator()) {
            if (!isPlainData(i.value)) {
                try {
                    checkPlainData(i.value, ".type_graph." + i.key);
                } catch (hash<ExceptionInfo> ex) {
                    not_plain{i.key} = sprintf("%s: %s", ex.err, ex.desc);
                }
            }
        }
        if (not_plain) {
            # the types of the table that each option type refers to, by type identity
            hash<string, *string> reached = {};
            foreach string action_name in (keys actions) {
                foreach hash<auto> i in (types.option_types{action_name}.pairIterator()) {
                    if (!reached.hasKey(i.value)) {
                        reached{i.value} = getNotPlainType(types.described{i.value}.type_info, table, not_plain);
                    }
                    if (*string key = reached{i.value}) {
                        DataProviderActionCatalog::reportDiscoveryFailure(discovery, "action",
                            "serialize-action-metadata", app + "/" + action_name, "PROVIDER-INDEX-ERROR",
                            sprintf("option %y: %s", i.key, not_plain{key}), NOTHING, app, action_name);
                        remove actions{action_name};
                        break;
                    }
                }
            }
        }

        # the descriptions of the option types of the indexed actions
        hash<string, bool> keys_used = {};
        foreach string action_name in (keys actions) {
            map keys_used{$1} = True, types.option_types{action_name}.iterator();
        }
        hash<string, hash<DataTypeInfo>> roots = map {$1: types.described{$1}.type_info}, keys keys_used;
        hash<string, hash<auto>> mismatches = checkAppTypes(roots, table);
        foreach hash<auto> action in (actions.pairIterator()) {
            # an action without options is indexed without them
            *hash<auto> options = action.value.options;
            if (!options) {
                continue;
            }
            foreach hash<auto> i in (types.option_types{action.key}.pairIterator()) {
                if (*hash<auto> mismatch = mismatches{i.value}) {
                    ProviderIndex::addIndexDiagnostic(ProviderIndexDiagnosticReason::OptionTypeMismatch, NOTHING, app,
                        action.key);
                    push type_info_mismatches, {"app": app, "action": action.key, "option": i.key} + mismatch;
                }
                if (refersToTypeGraph(options{i.key}.type_info)) {
                    options{i.key}.type_info.type_graph = table;
                }
            }
            actions{action.key}.options = options;
        }
        return actions;
    }

    #! Returns the key of the first type that is not plain data that a description refers to, if any
    private:internal static *string getNotPlainType(hash<auto> info, hash<string, hash<DataTypeInfo>> table,
            hash<string, string> not_plain) {
        hash<string, bool> seen = {};
        list<string> todo = ();
        addTypeRefs(info, \todo);
        while (todo) {
            string key = shift todo;
            if (seen{key}) {
                continue;
            }
            seen{key} = True;
            if (not_plain{key}) {
                return key;
            }
            if (*hash<auto> entry = table{key}) {
                addTypeRefs(entry, \todo);
            }
        }
    }

    #! Returns the serializable info of the given data provider factories that are registered
    /** The info is that returned by
        @ref DataProvider::AbstractDataProviderFactory::getInfoAsData() "AbstractDataProviderFactory::getInfoAsData()"
        with type information, read as static metadata (see
        @ref DataProvider::DataProviderStaticMetadataHelper "DataProviderStaticMetadataHelper"), with the unique keys
        of its type descriptions replaced, so that the same index is always written identically.

        @param factories the names of the factories in the index
        @param discovery the open discovery generation; info that is not plain data is reported as a failure

        @return the info of each registered factory, keyed by factory name; a factory that is not registered has
        no info
    */
    private:internal static hash<string, hash<auto>> getSerializableFactoryInfo(*list<string> factories,
            DataProviderDiscoverySession discovery) {
        hash<string, bool> registered = map {$1: True}, DataProvider::listFactories();
        hash<string, hash<auto>> rv = {};
        # the index is static metadata, so dynamic type and default value callbacks must not run
        DataProviderStaticMetadataHelper static_metadata();
        foreach string name in (factories) {
            # a factory that is not registered is never loaded here, which would change the registry
            if (!registered{name}) {
                continue;
            }
            try {
                # registered, so it is returned without loading a module
                *AbstractDataProviderFactory factory = DataProvider::getFactory(name);
                if (!factory) {
                    continue;
                }
                # unique keys identify objects by address, so they are replaced to make builds reproducible
                hash<auto> info = replaceUniqueKeys(factory.getInfoAsData(True));
                checkPlainData(info, "");
                rv{name} = info;
            } catch (hash<ExceptionInfo> ex) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery, "factory", "serialize-factory-info",
                    name, ex.err, ex.desc, ex.arg);
            }
        }
        return rv;
    }

    #! Return apps to include in the index
    private:internal static list<hash<DataProviderAppInfo>> getIndexApps(*list<string> apps) {
        list<hash<DataProviderAppInfo>> all_apps = DataProviderActionCatalog::getAllApps();
        if (!apps) {
            return all_apps;
        }

        hash<string, bool> app_filter = map {$1: True}, apps.iterator();
        list<hash<DataProviderAppInfo>> rv = ();
        foreach hash<DataProviderAppInfo> app in (all_apps) {
            if (remove app_filter{app.name}) {
                push rv, app;
            }
        }
        return rv;
    }

    #! Get YAML-serializable action options
    /** @param action the action
        @param types the option types of the action's app; each option type is described with the app's type table
        @param plain the path of each option type description in the action's index entry that is plain data is
            added here, so that checkPlainData() does not walk it again; the types of the table are checked by
            finishAppTypes()
    */
    private:internal static *hash<auto> getSerializableActionOptions(hash<DataProviderActionInfo> action,
            ProviderIndexAppTypes types, reference<hash<string, bool>> plain) {
        hash<auto> rv;
        foreach hash<auto> i in (action.options.pairIterator()) {
            hash<DataTypeInfo> type_info = types.describe(action.action, i.key, i.value.type);
            if (isPlainData(type_info)) {
                plain{".options." + i.key + ".type_info"} = True;
            }
            rv{i.key} = (i.value - "type") + {
                "type_info": type_info,
            };
        }
        return rv;
    }

    #! Checks that the given value contains only plain data that can be written to the index
    /** @param value the value to check
        @param path the path of the value in the action's index entry
        @param plain the paths of values known to be plain data, which are not walked again

        @throw PROVIDER-INDEX-ERROR the value contains an object or a call reference, such as a type option set to
        a closure
    */
    private:internal static checkPlainData(auto value, string path, *hash<string, bool> plain) {
        switch (value.typeCode()) {
            case NT_HASH:
                foreach hash<auto> i in (value.pairIterator()) {
                    string child = path + "." + i.key;
                    if (!plain{child}) {
                        checkPlainData(i.value, child, plain);
                    }
                }
                return;
            case NT_LIST:
                for (int i = 0; i < value.size(); ++i) {
                    checkPlainData(value[i], sprintf("%s[%d]", path, i), plain);
                }
                return;
            case NT_OBJECT:
                throw "PROVIDER-INDEX-ERROR", sprintf("%s: object of class %y cannot be indexed",
                    path.val() ? path.substr(1) : "<root>", value.className());
        }
        if (value.callp()) {
            throw "PROVIDER-INDEX-ERROR", sprintf("%s: a call reference cannot be indexed",
                path.val() ? path.substr(1) : "<root>");
        }
    }

    #! Returns @ref True if the given value contains only plain data that can be written to the index
    /** The test of checkPlainData(), without the path of each value, which only an error needs */
    private:internal static bool isPlainData(auto value) {
        switch (value.typeCode()) {
            case NT_HASH:
                foreach auto v in (value.iterator()) {
                    if (!isPlainData(v)) {
                        return False;
                    }
                }
                return True;
            case NT_LIST:
                foreach auto v in (value) {
                    if (!isPlainData(v)) {
                        return False;
                    }
                }
                return True;
            case NT_OBJECT:
                return False;
        }
        return !value.callp();
    }

    #! Checks that the option type descriptions of an app restore equivalent types
    /** Index consumers that need a type object create it from the indexed description with
        @ref DataProvider::AbstractDataProviderType::get() "AbstractDataProviderType::get()"; a description that does
        not restore an equivalent type is recorded in the index summary so that the loss of fidelity is visible
        rather than silent.

        The types are restored in one restoration, so that each type of the app's type table is restored once, and
        the restored types are described with one type table of their own.  Each description is compared with the
        description of the type restored from it; the keys of the two tables are matched as the descriptions refer
        to them, and a restored type must correspond to one described type, so that the time and memory the check
        takes are proportional to the distinct types of the app.

        @param roots the option type descriptions, by type identity
        @param table the app's type table

        @return the descriptions that do not restore an equivalent type, by type identity: a hash with a \c path
        key giving the first differing key of the description, or an \c error key if the type cannot be restored
    */
    private:internal static hash<string, hash<auto>> checkAppTypes(hash<string, hash<DataTypeInfo>> roots,
            hash<string, hash<DataTypeInfo>> table) {
        hash<string, hash<auto>> rv = {};
        if (!roots) {
            return rv;
        }
        hash<string, AbstractDataProviderType> restored;
        try {
            restored = restoreAppTypes(roots, table);
        } catch (hash<ExceptionInfo> ex) {
            # the types that cannot be restored are found by restoring each on its own; each is compared on its own,
            # since types restored separately do not share the types they refer to
            foreach hash<auto> i in (roots.pairIterator()) {
                hash<DataTypeInfo> info = i.value;
                info.type_graph = table;
                if (*hash<auto> mismatch = checkRestoredTypes({i.key: info}, table,
                        hash<string, AbstractDataProviderType> sub () {
                            return {i.key: AbstractDataProviderType::get(info)};
                        }){i.key}) {
                    rv{i.key} = mismatch;
                }
            }
            return rv;
        }
        return checkRestoredTypes(roots, table, hash<string, AbstractDataProviderType> sub () { return restored; });
    }

    #! Compares option type descriptions with the descriptions of the types restored from them
    /** @param roots the option type descriptions, by type identity
        @param table the app's type table
        @param restore returns the types restored from the descriptions, by type identity

        @return the descriptions that do not restore an equivalent type, by type identity
    */
    private:internal static hash<string, hash<auto>> checkRestoredTypes(hash<string, hash<DataTypeInfo>> roots,
            hash<string, hash<DataTypeInfo>> table, code<hash<string, AbstractDataProviderType>()> restore) {
        hash<string, hash<auto>> rv = {};
        hash<string, AbstractDataProviderType> restored;
        try {
            restored = restore();
        } catch (hash<ExceptionInfo> ex) {
            map rv{$1} = {"error": sprintf("%s: %s", ex.err, ex.desc)}, keys roots;
            return rv;
        }
        # the restored types are described with one type table, whose types correspond to those of the app's table
        DataTypeGraphBuilder builder();
        hash<string, hash<DataTypeInfo>> descriptions = {};
        foreach hash<auto> i in (restored.pairIterator()) {
            try {
                descriptions{i.key} = builder.add(i.value);
            } catch (hash<ExceptionInfo> ex) {
                rv{i.key} = {"error": sprintf("%s: %s", ex.err, ex.desc)};
            }
        }
        ProviderIndexTypeGraphComparison comparison(table, builder.getTypes());
        foreach hash<auto> i in (descriptions.pairIterator()) {
            if (*string path = comparison.getDifference(roots{i.key}, i.value)) {
                rv{i.key} = {"path": path};
            }
        }
        return rv;
    }

    #! Restores the option types of an app in one restoration
    /** @param roots the option type descriptions, by type identity
        @param table the app's type table

        @return the restored types, by type identity
    */
    private:internal static hash<string, AbstractDataProviderType> restoreAppTypes(hash<string, hash<DataTypeInfo>> roots,
            hash<string, hash<DataTypeInfo>> table) {
        # the types are the types of the fields of a hash type, which is restored with the type table
        HashDataType holder("ProviderIndexRestoreCheck");
        hash<DataTypeInfo> info = holder.getInfo();
        hash<DataFieldInfo> field = new QoreDataField("type", NOTHING, AbstractDataProviderTypeMap."auto").getInfo();
        remove field.example_value;
        info.fields = map {$1.key: field + {"name": $1.key, "display_name": $1.key, "type": $1.value}},
            roots.pairIterator();
        info.type_graph = table;
        return map {$1.key: $1.value.getType()}, AbstractDataProviderType::get(info).getFields().pairIterator();
    }

    #! Returns the path of the first difference between two type descriptions, ignoring unique keys
    private:internal static *string getTypeInfoDifference(auto a, auto b, string path) {
        if (a.typeCode() == NT_HASH && b.typeCode() == NT_HASH) {
            foreach string key in (keys (a + b)) {
                if (key == "unique_key") {
                    continue;
                }
                if (*string rv = getTypeInfoDifference(a{key}, b{key}, path + "." + key)) {
                    return rv;
                }
            }
            return;
        }
        if (a.typeCode() == NT_LIST && b.typeCode() == NT_LIST && a.size() == b.size()) {
            # accepted and returned types are sets; their order is that of the hash they are the keys of
            if (path =~ /\.types_(accepted|returned)$/) {
                return sort(a) == sort(b) ? NOTHING : path.substr(1);
            }
            for (int i = 0; i < a.size(); ++i) {
                if (*string rv = getTypeInfoDifference(a[i], b[i], sprintf("%s[%d]", path, i))) {
                    return rv;
                }
            }
            return;
        }
        return a === b ? NOTHING : (path.val() ? path.substr(1) : "<root>");
    }

    #! Get YAML-serializable data provider info
    private:internal static *hash<auto> getSerializableDataProviderInfo(*hash<auto> info) {
        if (!info) {
            return;
        }
        hash<auto> rv;
        foreach hash<auto> i in (info.pairIterator()) {
            if (i.key == "bulk_read_shapes" || i.key == "bulk_create_shapes" || i.key == "bulk_upsert_shapes") {
                rv{i.key} = map AbstractDataProcessor::shapeName($1), i.value;
            } else {
                rv{i.key} = i.value;
            }
        }
        foreach string key in (DataProviderInfoOptionMembers) {
            if (rv{key}) {
                rv{key} = getSerializableDataProviderOptions(rv{key});
            }
        }
        if (info.expressions) {
            # The type descriptions in one expression catalog share a key space. getInfo() supplies
            # process-local keys, so give each distinct key a stable name in traversal order.
            ProviderIndexUniqueKeys signature_keys();
            rv.expressions = map {
                $1.key: $1.value + getSerializableExpressionType("return_type", $1.value.return_type, signature_keys) + {
                    "args": (map $1 + getSerializableExpressionType("type", $1.type, signature_keys), $1.value.args),
                }
            }, info.expressions.pairIterator();
        }
        foreach string key in ("events", "messages") {
            if (info{key}) {
                rv{key} = map {$1.key: {
                    "desc": $1.value.desc,
                    "type": $1.value.type.getBaseTypeName(),
                }}, info{key}.pairIterator();
            }
        }
        return rv;
    }

    #! Keep the compact base name for older readers and describe types that the name cannot restore.
    private:internal static hash<auto> getSerializableExpressionType(string key, AbstractDataProviderType type,
            ProviderIndexUniqueKeys signature_keys) {
        string base = type.getBaseTypeName();
        hash<auto> rv;
        rv{key} = base;
        if (type !== AbstractDataProviderTypeMap{base}) {
            hash<DataTypeInfo> info;
            try {
                info = type.getInfo();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "DATA-TYPE-INFO-ERROR") {
                    rethrow;
                }
                # A graph already has stable keys. Renaming just its unique_key members would
                # separate them from the corresponding type_ref and table keys.
                hash<DataTypeGraphInfo> graph = type.getInfoGraph();
                graph.type.type_graph = graph.types;
                rv{key + "_info"} = graph.type;
                return rv;
            }
            rv{key + "_info"} = signature_keys.replace(info);
        }
        return rv;
    }

    #! Get YAML-serializable data provider options
    private:internal static *hash<auto> getSerializableDataProviderOptions(*hash<auto> options) {
        return map {$1.key: $1.value + {
            "type": (map $1.getBaseTypeName(), $1.value.type),
        }}, options.pairIterator();
    }

    #! Prepares an index worker process before any provider module is loaded
    /** Enters index build mode and sets the environment for the worker's batch: \c QORE_DATA_PROVIDERS names only
        the batch's environment modules, and the TypeScript app catalogue settings
        (\c QORE_TYPESCRIPT_MASTER_ACTION_SCRIPT and \c QORE_TYPESCRIPT_ACTION_SCRIPTS) are removed unless the
        batch indexes the catalogue, so that a worker that loads the TypeScriptActionInterface module for another
        reason does not load the whole catalogue.

        @ref runIndexWorker() calls this method itself, before running its setup code; a worker command that
        loads modules of its own before calling @ref runIndexWorker() must call this method first.

        @param batch_path the path to the batch file, given to the worker command as its last argument

        @throw PROVIDER-INDEX-WORKER-ERROR the batch file cannot be read
        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information: a worker enters index
        build mode, in which the process does not read the index that the host published (see
        @ref providerindexutil_published_index)

        @par Example:
        A worker command for an application whose own modules load provider modules:
        @code{.py}
#!/usr/bin/env qore
%requires ProviderIndex

exit(ProviderIndex::runIndexWorker(ARGV[0], sub () {
    load_module("MyAppProviderSupport");
}));
        @endcode

        @since %ProviderIndex 1.2
    */
    static prepareIndexWorker(string batch_path) [dom=PROCESS_CONTROL,FILESYSTEM] {
        # a worker enters build mode (qore#7611)
        checkPublishedIndexChange("ProviderIndex::prepareIndexWorker", "enter the build mode of");
        getWorkerBatch(batch_path);
    }

    #! Runs one index worker
    /** A worker is a process started by @ref createDataProviderIndex() when
        @ref ProviderIndexCreateOptions::workers "workers" is set.  It enters index build mode, loads the provider
        modules of its batch, materializes their apps and actions, and writes their index metadata and its discovery
        report to the build's staging directory; it never writes the index itself.

        @param batch_path the path to the batch file, given to the worker command as its last argument
        @param setup optional code run after the worker process is prepared (see @ref prepareIndexWorker()) and
        before the batch is indexed, such as loading modules that the embedding application requires; an exception
        it raises is reported by the build as the worker's error

        @return the exit code for the worker process: 0 if the batch was indexed, including when some of its apps or
        actions could not be initialized, which the build records, 1 if its discovery failed otherwise, in which case
        the build reports the failures, or 2 if the worker failed

        @throw PROVIDER-INDEX-REGISTRATION-DENIED the calling code is sandboxed
        @throw INVALID-FUNCTION-ACCESS the calling code may not read external information: a worker enters index
        build mode, in which the process does not read the index that the host published (see
        @ref providerindexutil_published_index)

        @par Example:
        A worker command:
        @code{.py}
#!/usr/bin/env qore
%requires ProviderIndex

exit(ProviderIndex::runIndexWorker(ARGV[0]));
        @endcode

        @see prepareIndexWorker()

        @since %ProviderIndex 1.2
    */
    static int runIndexWorker(string batch_path, *code<nothing()> setup) [dom=PROCESS_CONTROL,FILESYSTEM] {
        # a worker enters build mode (qore#7611)
        checkPublishedIndexChange("ProviderIndex::runIndexWorker", "enter the build mode of");
        DataProviderStaticMetadataHelper static_metadata();
        hash<auto> batch;
        try {
            batch = getWorkerBatch(batch_path);
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("ProviderIndex worker: %s\n", get_exception_string(ex));
            return 2;
        }

        hash<auto!> result = {"id": batch.id};
        int rc;
        # the diagnostics of the worker travel back to the build with the worker's result; the build applies its limit
        hash<ProviderIndexInspectionInfo> inspection = ProviderIndexUtil::inspect(hash<auto> sub () {
            if (setup) {
                setup();
            }
            return indexWorkerBatch(batch);
        }, ProviderIndexUtil::MaxDiagnosticsLimit);
        if (*hash<ExceptionInfo> ex = inspection.exception) {
            # the error is reported by the build; normalize exception strings before formatting so invalid non-UTF-8
            # bytes never throw ENCODING-CONVERSION-ERROR before the worker writes its result
            string err_str = ex.err.typeCode() == NT_STRING
                ? normalizeToUtf8(ex.err)
                : normalizeToUtf8(sprintf("%s", ex.err));
            string desc_str = ex.desc.typeCode() == NT_STRING
                ? normalizeToUtf8(ex.desc)
                : normalizeToUtf8(sprintf("%s", ex.desc));
            result.error = sprintf("%s: %s", err_str, desc_str);
            try {
                result.error_detail = normalizeToUtf8(get_exception_string(ex));
            } catch (hash<ExceptionInfo> fex) {
                result.error_detail = result.error;
            }
            rc = 2;
        } else {
            result += inspection.result;
            # the failures of individual apps and actions are recorded by the build
            rc = result.report.failures ? 1 : 0;
        }
        result.diagnostics = toPlainData(inspection.diagnostics);
        try {
            writeFileAtomic(batch.result_path, packIndexData(result));
        } catch (hash<ExceptionInfo> ex) {
            stderr.printf("ProviderIndex worker: cannot write the result to %y: %s\n", batch.result_path,
                get_exception_string(ex));
            return 2;
        }
        if (result.error) {
            stderr.printf("ProviderIndex worker: %s\n", result.error_detail);
        }
        return rc;
    }

    #! Returns the worker's batch; the first call also prepares the worker process for it
    private:internal static hash<auto> getWorkerBatch(string batch_path) {
        if (worker_batch) {
            return worker_batch;
        }
        # the index being replaced is never read while its replacement is built
        setBuildMode(True);

        hash<auto> batch;
        try {
            batch = unpackIndexData(ReadOnlyFile::readBinaryFile(batch_path));
        } catch (hash<ExceptionInfo> ex) {
            throw "PROVIDER-INDEX-WORKER-ERROR", sprintf("cannot read batch file %y: %s: %s", batch_path, ex.err,
                ex.desc);
        }

        # the worker loads only the environment modules of its batch; getenv() is read when they are loaded
        list<string> environment = map $1.name, batch.items, $1.type == "environment";
        if (environment) {
            setenv("QORE_DATA_PROVIDERS", environment.join(PathSep));
        } else {
            unsetenv("QORE_DATA_PROVIDERS");
        }
        # only the TypeScript worker loads the TypeScript app catalogue
        if (!(select batch.items, $1.type == "typescript" || $1.name == "TypeScriptActionInterface")) {
            unsetenv("QORE_TYPESCRIPT_MASTER_ACTION_SCRIPT");
            unsetenv("QORE_TYPESCRIPT_ACTION_SCRIPTS");
        }
        return worker_batch = batch;
    }

    #! Indexes the providers of one worker batch
    /** @param batch the batch

        @return the worker result, without its \c id
    */
    private:internal static hash<auto> indexWorkerBatch(hash<auto> batch) {
        *list<string> app_filter = batch.apps;
        *DataProviderDiscoverySession discovery = DataProviderActionCatalog::beginDiscovery((), app_filter);
        *DataProviderQualifiedDiscovery qualification;
        on_exit if (discovery) {
            DataProviderActionCatalog::abortDiscovery(discovery);
        }
        on_exit if (qualification) {
            DataProviderActionCatalog::discardQualifiedDiscovery(qualification);
        }

        # make sure that all data providers are initialized immediately
        DataProvider::setOptions(DPO_DisableOnDemandInitialization | DPO_EnableOnDemandActions);

        # factories registered by the batch's modules are indexed only if the build does not know them already
        hash<DataProviderIndexInfo> index = <DataProviderIndexInfo>{
            "factorymap": DataProvider::FactoryMap,
        };
        bool environment;
        bool typescript;
        foreach hash<auto> item in (batch.items) {
            switch (item.type) {
                case "module": {
                    # the same load as DataProvider::registerKnownFactoriesWithReport()
                    int sp = ImplicitModuleTransaction::savepoint();
                    try {
                        load_module(item.name);
                        ImplicitModuleTransaction::commit(sp);
                    } catch (hash<ExceptionInfo> ex) {
                        ImplicitModuleTransaction::rollback(sp);
                        DataProviderActionCatalog::reportDiscoveryFailure(discovery, "factory", "load-known-factory",
                            item.name, ex.err, ex.desc, ex.arg, NOTHING, NOTHING, item.name);
                    }
                    break;
                }
                case "environment":
                    # QORE_DATA_PROVIDERS is set to the batch's environment modules by the build
                    environment = True;
                    break;
                case "typescript":
                    # loaded after the factories are collected, as in a single-process build
                    typescript = True;
                    break;
                default:
                    throw "PROVIDER-INDEX-WORKER-ERROR", sprintf("unknown index worker batch item type %y",
                        item.type);
            }
        }

        if (environment && getenv("QORE_DATA_PROVIDERS")) {
            try {
                foreach hash<DataProviderEnvironmentLoadFailureInfo> failure in
                        (DataProvider::loadProvidersFromEnvironmentWithReport()) {
                    DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                        "source", failure.phase, failure.module,
                        failure.error, failure.description, failure.argument,
                        NOTHING, NOTHING, failure.module);
                }
            } catch (hash<ExceptionInfo> ex) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "source", "load-environment", "QORE_DATA_PROVIDERS",
                    ex.err, ex.desc, ex.arg);
            }
        }

        # a single-process build indexes every factory registered by the time the environment modules have been
        # loaded, including factories registered by known factory modules that are not known factories
        # themselves, so every worker does the same
        if (batch.collect_factories) {
            addDataProviderFactories(\index, discovery);
        }

        if (typescript) {
            tryLoadTypeScriptActionInterface(discovery);
        }

        list<hash<auto>> type_info_mismatches = ();
        int scheme_registry_revision = snapshotIndex(\index, discovery, app_filter, \type_info_mismatches);

        hash<auto!> rv = {
            "type_info_mismatches": type_info_mismatches,
        };
        try {
            # the failures of individual apps and actions are recorded by the build
            qualification = DataProviderActionCatalog::sealDiscovery(discovery, True);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DATA-PROVIDER-DISCOVERY-ERROR" && ex.arg.typeCode() == NT_HASH) {
                discovery = NOTHING;
                rv.report = toPlainData(ex.arg);
                return rv;
            }
            rethrow;
        }
        discovery = NOTHING;
        hash<DataProviderDiscoveryReportInfo> report = qualification.getReport();
        rv.report = toPlainData(report);
        # the build does not load the worker's modules, so the owners of the failures are resolved here
        hash<string, string> module_names = getModuleNames();
        rv.failure_modules = map {normalizeToUtf8($1.module_context): getFailureModule($1.module_context, module_names)},
            report.unavailable, exists getFailureModule($1.module_context, module_names);
        return rv + ConnectionSchemeCache::publishStableRegistrySnapshot(
            scheme_registry_revision, hash<auto> sub () {
                return DataProviderActionCatalog::publishQualifiedDiscovery(
                    qualification, hash<auto> sub () {
                        return writeWorkerFragments(index, batch);
                    });
                });
    }

    #! Writes the index metadata of each app indexed by a worker to the build's staging directory
    /** @param index the worker's index
        @param batch the batch

        @return the maps of the worker's index, except its actions, and a description of each app's metadata
    */
    private:internal static hash<auto> writeWorkerFragments(hash<DataProviderIndexInfo> index, hash<auto> batch) {
        hash<auto> apps = {};
        foreach string app in (keys index.appinfomap) {
            *hash<auto> actions = index.actioninfomap{app};
            # the fragment has the format of the app's metadata cache chunk; its actions refer to one type table
            *hash<auto> stored = exists actions ? getStoredAppActions(actions) : NOTHING;
            binary data = packStoredMetadataCacheChunk(app, index.appinfomap{app}, stored);
            string file = sprintf("%s%s.msgpack", batch.prefix, digest("sha256", app).toHex());
            writeFileAtomic(batch.staging_dir + DirSep + file, data);
            apps{app} = {
                "file": file,
                "size": data.size(),
                "sha256": digest("sha256", data).toHex(),
                "info_sha256": digest("sha256", packIndexData(index.appinfomap{app})).toHex(),
                "has_actions": exists actions,
                # the digest of each action in the stored form, whose option type descriptions refer to the types
                # of the fragment's type table, and the digest of the table
                "action_sha256": (map {$1.key: digest("sha256", packIndexData($1.value)).toHex()},
                    stored.actions.pairIterator()) ?? {},
                "type_graph_sha256": stored.type_graph
                    ? digest("sha256", packIndexData(stored.type_graph)).toHex()
                    : NOTHING,
            };
        }
        return {
            "factorymap": index.factorymap - keys DataProvider::FactoryMap,
            # the info of the known factories too, since the calling process does not load them
            "factoryinfomap": index.factoryinfomap ?? {},
            "appmap": index.appmap ?? {},
            "schememap": index.schememap ?? {},
            "appinfomap": index.appinfomap ?? {},
            "apps": apps,
        };
    }

    #! Returns the given value with all objects and call references replaced by descriptions and strings normalized to valid UTF-8
    /** Distinct hash keys whose raw bytes normalize to the same UTF-8 string are disambiguated with a \c "#N"
        suffix so no entry is silently dropped; keys that are already valid UTF-8 keep their original names.
    */
    private:internal static auto toPlainData(auto value) {
        switch (value.typeCode()) {
            case NT_HASH:
                return normalizeHashKeys(value, True);
            case NT_LIST:
                return map toPlainData($1), value;
            case NT_OBJECT:
                return sprintf("<object of class %s>", value.className());
            case NT_STRING:
                return normalizeToUtf8(value);
        }
        if (value.callp()) {
            return "<call reference>";
        }
        return value;
    }

    #! Builds the index with worker processes
    private:internal static hash<auto> createDataProviderIndexWithWorkers(hash<DataProviderIndexInfo> index,
            hash<ProviderIndexCreateOptions> opts, date start) {
%ifdef NoProcess
        throw "PROVIDER-INDEX-WORKER-ERROR", "the process module 2.2 or later is required; index worker processes "
            "cannot be started";
%else
        list<hash<auto>> batches = planWorkerBatches(opts);
        list<string> command = opts.worker_command ?? getDefaultWorkerCommand();
        if (!command) {
            throw "PROVIDER-INDEX-WORKER-ERROR", "the index worker command is empty";
        }

        # the staging directory is in the index directory, so worker output never crosses file systems
        # a random suffix, not the PID, which is external information that the calling code may not read (qore#9153)
        string staging_dir = sprintf("%s%s.qore-index-build-%s-%d", getWritableIndexDir(), DirSep,
            get_random_bytes(8).toHex(), clock_getmicros());
        mkdir(staging_dir, 0700);
        on_exit removeStagingDir(staging_dir);

        # workers inherit this process's environment, which is changed only while they are started
        hash<string, *string> saved_env = setWorkerEnvironment();
        on_exit restoreWorkerEnvironment(saved_env);

        # a build is cancelled by cancelWorkers() while it runs
        int generation = getCancelGeneration();

        # run the workers
        int count = batches.size();
        int next = 0;
        Mutex lock();
        hash<string, hash<auto>> runs = {};
        Counter running();
        # a worker that fails outright (as opposed to reporting discovery failures) fails the build, so no further
        # workers are started; such failures usually have a common cause, such as a missing required module
        bool abort;
        int threads = opts.workers < count ? opts.workers : count;
        {
            on_error {
                {
                    lock.lock();
                    on_exit lock.unlock();
                    abort = True;
                }
                running.waitForZero();
            }
            for (int i = 0; i < threads; ++i) {
                running.inc();
                {
                    on_error running.dec();
                    background sub () {
                        on_exit running.dec();
                        while (True) {
                            hash<auto> batch;
                            {
                                lock.lock();
                                on_exit lock.unlock();
                                if (next == count || abort || isCancelled(generation)) {
                                    return;
                                }
                                batch = batches[next++];
                            }
                            ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelInfo,
                                "index worker %s started for %y", batch.id, map $1.name, batch.items);
                            hash<auto> run = runWorker(batch, command, staging_dir, opts.worker_timeout_ms, generation);
                            # the progress of a build that runs for minutes, for the log of the caller: the apps of the
                            # batch and the seconds it took
                            ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelInfo,
                                "index worker %s finished in %.1f s with exit code %y: %d app(s)%s",
                                batch.id, run.elapsed.durationSecondsFloat(), run.exit_code, run.result.apps.size(),
                                run.timed_out ? sprintf("; it did not finish within %d ms and was terminated",
                                    opts.worker_timeout_ms) : "");
                            lock.lock();
                            on_exit lock.unlock();
                            runs{batch.id} = run;
                            if (getWorkerRunError(run, opts.worker_timeout_ms)) {
                                abort = True;
                            }
                        }
                    }();
                }
            }
        }
        running.waitForZero();
        if (isCancelled(generation)) {
            throw "PROVIDER-INDEX-CANCELLED", "the index build was cancelled; no index was published";
        }
        restoreWorkerEnvironment(saved_env);
        saved_env = {};

        # resolve the seeded and known factories and seeded dependencies with this process's modules
        hash<string, string> module_names = getModuleNames();
        index.factorymap += DataProvider::FactoryMap;
        index.factorymap = map {$1.key: moduleDependency($1.value, module_names)}, index.factorymap.pairIterator();
        foreach string section in (("appmap", "schememap")) {
            foreach string key in (keys index{section}) {
                index{section}{key} = map {moduleDependency($1, module_names): True}, keys index{section}{key};
            }
        }
        hash<string, bool> seeded_apps = (map {$1: True}, keys index.appmap) ?? {};

        list<hash<DataProviderDiscoveryFailureInfo>> failures = ();
        # the failures of individual apps and actions, which are recorded in the index
        list<hash<DataProviderDiscoveryFailureInfo>> unavailable = ();
        # the module names of the owners of the failures, resolved by the workers
        hash<string, string> failure_modules = {};
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> expected = opts.expected_inventory ?? ();
        map expected += <DataProviderDiscoveryExpectedIdentityInfo>{"app": $1}, opts.apps;
        hash<string, bool> report_apps = {};
        hash<string, bool> report_actions = {};
        list<hash<auto>> type_info_mismatches = ();
        hash<string, bool> type_info_mismatch_keys = {};
        list<hash<auto>> worker_summary = ();

        # merged state: factories registered by workers, their info and its digest, app info, action digests, and the
        # fragments of each app
        hash<string, hash<auto>> worker_factories = {};
        hash<string, hash<auto>> worker_factory_info = {};
        hash<string, hash<auto>> worker_factory_info_sha256 = {};
        hash<string, hash<auto>> appinfomap = {};
        hash<string, string> app_info_sha256 = {};
        hash<string, hash<string, string>> action_sha256 = {};
        hash<string, list<hash<auto>>> app_sources = {};
        # the first description of each action: its digests and fragment
        hash<string, hash<string, hash<auto>>> action_sources = {};
        # the actions that two workers describe with other digests, which are compared when the fragments are read
        list<hash<auto>> action_rechecks = ();

        code conflict = sub (string kind, string identity, string desc, *string app, *string action) {
            failures += <DataProviderDiscoveryFailureInfo>{
                "generation": 0,
                "kind": kind,
                "phase": "worker-merge",
                "identity": identity,
                "app": app,
                "action": action,
                "error": "PROVIDER-INDEX-WORKER-CONFLICT",
                "description": desc,
            };
        };

        list<string> not_run = ();
        foreach hash<auto> batch in (batches) {
            *hash<auto> run = runs{batch.id};
            if (!run) {
                not_run += batch.id;
                continue;
            }
            *hash<auto> result = run.result;
            # the diagnostics that the worker reported travel back with its result
            if (result.diagnostics) {
                ProviderIndex::mergeIndexDiagnostics(result.diagnostics);
            }
            list<string> items = map $1.name, batch.items;
            worker_summary += {
                "id": batch.id,
                "items": items,
                "exit_code": run.exit_code,
                "elapsed": run.elapsed,
                "apps": result.apps.size(),
            };

            if (*string error = getWorkerRunError(run, opts.worker_timeout_ms)) {
                failures += <DataProviderDiscoveryFailureInfo>{
                    "generation": 0,
                    "kind": "source",
                    "phase": "worker",
                    "identity": batch.id,
                    "error": "PROVIDER-INDEX-WORKER-ERROR",
                    "description": sprintf("index worker %s for %y failed: %s", batch.id, items, error),
                    "argument": {
                        "items": items,
                        "exit_code": run.exit_code,
                        "stderr": run.stderr,
                        # a worker that did not finish within worker_timeout_ms, which ends a hung worker
                        "timed_out": run.timed_out ?? False,
                    },
                };
                continue;
            }

            # the result is plain data, so its typed hashes are restored
            failures += map cast<hash<DataProviderDiscoveryFailureInfo>>($1), result.report.failures;
            unavailable += map cast<hash<DataProviderDiscoveryFailureInfo>>($1), result.report.unavailable;
            map failure_modules{$1.key} = $1.value, (result.failure_modules ?? {}).pairIterator();
            expected += map cast<hash<DataProviderDiscoveryExpectedIdentityInfo>>($1), result.report.expected;
            map report_apps{$1} = True, result.report.apps;
            map report_actions{$1} = True, result.report.actions;
            foreach hash<auto> mismatch in (result.type_info_mismatches) {
                string key = sprintf("%s/%s/%s", mismatch.app, mismatch.action, mismatch.option);
                if (!type_info_mismatch_keys{key}) {
                    type_info_mismatch_keys{key} = True;
                    type_info_mismatches += mismatch;
                }
            }

            foreach hash<auto> i in (result.factorymap.pairIterator()) {
                if (index.factorymap{i.key}) {
                    # seeded and known factories take precedence, as in a single-process build
                    continue;
                }
                if (*hash<auto> other = worker_factories{i.key}) {
                    if (other.module != i.value) {
                        conflict("factory", i.key, sprintf("data provider factory %y is registered by module %y "
                            "in worker %s and by module %y in worker %s", i.key, other.module, other.worker,
                            i.value, batch.id));
                    }
                    continue;
                }
                worker_factories{i.key} = {"module": i.value, "worker": batch.id};
            }
            foreach hash<auto> i in (result.factoryinfomap.pairIterator()) {
                string sha256 = digest("sha256", packIndexData(i.value)).toHex();
                if (*hash<auto> other = worker_factory_info_sha256{i.key}) {
                    if (other.sha256 != sha256) {
                        conflict("factory", i.key, sprintf("data provider factory %y is described differently by "
                            "worker %s and by worker %s; first difference: %s", i.key, other.worker, batch.id,
                            getTypeInfoDifference(worker_factory_info{i.key}, i.value, "")));
                    }
                    continue;
                }
                worker_factory_info_sha256{i.key} = {"sha256": sha256, "worker": batch.id};
                worker_factory_info{i.key} = i.value;
            }
            foreach hash<auto> i in (result.appmap.pairIterator()) {
                if (!seeded_apps{i.key}) {
                    map index.appmap{i.key}{$1} = True, keys i.value;
                }
            }
            foreach hash<auto> i in (result.schememap.pairIterator()) {
                map index.schememap{i.key}{$1} = True, keys i.value;
            }

            foreach hash<auto> i in (result.apps.pairIterator()) {
                string app = i.key;
                if (*string sha256 = app_info_sha256{app}) {
                    if (sha256 != i.value.info_sha256) {
                        # the supports_* flags describe the app's actions, of which each worker may have registered
                        # only some; the app has a capability if any of its actions has it
                        hash<auto> info = result.appinfomap{app};
                        list<string> flags = select keys (appinfomap{app} + info), $1 =~ /^supports_/;
                        if (packIndexData(appinfomap{app} - flags) == packIndexData(info - flags)) {
                            map appinfomap{app}{$1} = appinfomap{app}{$1} || info{$1}, flags;
                        } else {
                            conflict("app", app, sprintf("data provider app %y is described differently by two "
                                "index workers (the second is worker %s); first difference: %s", app, batch.id,
                                getTypeInfoDifference(appinfomap{app} - flags, info - flags, "")), app);
                        }
                    }
                } else {
                    app_info_sha256{app} = i.value.info_sha256;
                    appinfomap{app} = result.appinfomap{app};
                }
                hash<auto> source = {
                    "fragment": i.value{"file", "size", "sha256"},
                    "type_graph_sha256": i.value.type_graph_sha256,
                    "worker": batch.id,
                };
                foreach hash<auto> j in (i.value.action_sha256.pairIterator()) {
                    if (*hash<auto> first = action_sources{app}{j.key}) {
                        # the option type descriptions refer to the types of the type table of each fragment, whose
                        # keys depend on the other actions of the fragment, so descriptions with other digests are
                        # compared when the fragments are read
                        if (first.sha256 != j.value || first.type_graph_sha256 !== source.type_graph_sha256) {
                            push action_rechecks, {
                                "app": app,
                                "action": j.key,
                                "first": first,
                                "second": source + {"sha256": j.value},
                            };
                        }
                    } else {
                        action_sha256{app}{j.key} = j.value;
                        action_sources{app}{j.key} = source + {"sha256": j.value};
                    }
                }
                if (i.value.has_actions) {
                    app_sources{app} += i.value{"file", "size", "sha256"};
                }
            }
        }
        map index.factorymap{$1.key} = $1.value.module, worker_factories.pairIterator();
        # the actions that two workers describe with other digests conflict if they describe them differently
        if (action_rechecks) {
            # the actions of each fragment read, by file
            hash<string, *hash<auto>> fragment_actions = {};
            foreach hash<auto> recheck in (action_rechecks) {
                *string difference;
                try {
                    hash<auto> first = getFragmentAction(staging_dir, recheck.app, recheck.action,
                        recheck.first.fragment, \fragment_actions);
                    hash<auto> second = getFragmentAction(staging_dir, recheck.app, recheck.action,
                        recheck.second.fragment, \fragment_actions);
                    difference = getActionDifference(first, second);
                } catch (hash<ExceptionInfo> ex) {
                    difference = sprintf("%s: %s", ex.err, ex.desc);
                }
                if (difference) {
                    conflict("action", recheck.app + "/" + recheck.action, sprintf("data provider action %y of app "
                        "%y is described differently by two index workers (the second is worker %s); first "
                        "difference: %s", recheck.action, recheck.app, recheck.second.worker, difference),
                        recheck.app, recheck.action);
                }
            }
        }
        if (not_run) {
            failures += <DataProviderDiscoveryFailureInfo>{
                "generation": 0,
                "kind": "source",
                "phase": "worker",
                "identity": "index-build",
                "error": "PROVIDER-INDEX-WORKER-ERROR",
                "description": sprintf("%d index worker batch(es) were not run because an index worker failed",
                    not_run.size()),
                "argument": {
                    "batches": not_run,
                },
            };
        }

        # the expected inventory of the build and of every worker must be present in the merged index
        hash<string, bool> expected_keys = {};
        list<hash<DataProviderDiscoveryExpectedIdentityInfo>> merged_expected = ();
        foreach hash<DataProviderDiscoveryExpectedIdentityInfo> identity in (expected) {
            string key = identity.app + "/" + (identity.action ?? "");
            if (expected_keys{key}) {
                continue;
            }
            expected_keys{key} = True;
            merged_expected += identity;
            if (identity.action ? !exists action_sha256{identity.app}{identity.action}
                    : !exists appinfomap{identity.app}) {
                # a missing app or action is recorded in the index
                unavailable += <DataProviderDiscoveryFailureInfo>{
                    "generation": 0,
                    "kind": identity.action ? "action" : "app",
                    "phase": "expected-inventory",
                    "identity": identity.action ? key : identity.app,
                    "app": identity.app,
                    "action": identity.action,
                    "error": "DATA-PROVIDER-EXPECTED-IDENTITY-MISSING",
                    "description": sprintf("expected data provider identity %y is not registered",
                        identity.action ? key : identity.app),
                };
            }
        }

        # an identity missing in one worker's scope can be registered by another worker
        unavailable = map $1, unavailable, $1.phase != "expected-inventory"
            || (exists $1.action ? !exists action_sha256{$1.app}{$1.action} : !exists appinfomap{$1.app});
        hash<DataProviderDiscoveryReportInfo> report = <DataProviderDiscoveryReportInfo>{
            "generation": 0,
            "start_revision": 0,
            "sealed_revision": 0,
            "complete": !failures && !unavailable,
            "expected": merged_expected,
            "apps": sort(keys report_apps),
            "actions": sort(keys report_actions),
            "failures": failures,
            "unavailable": unavailable,
        };
        # the failures of the workers are diagnostics of the build
        reportBlockingDiagnostics(failures, module_names + failure_modules);
        reportFailureMapDiagnostics(getFailureMap(unavailable, module_names + failure_modules));
        if (failures) {
            throw "DATA-PROVIDER-DISCOVERY-ERROR", sprintf("data provider index workers reported %d failure(s)",
                failures.size()), report;
        }

        report = normalizeDiscoveryReport(report);
        # write the index one app at a time from the worker fragments; every factory registered by a worker has its
        # info in the index, and seeded info takes precedence, like the seeded module of a factory
        hash<auto> maps = {
            "factorymap": index.factorymap,
            "factoryinfomap": (map {$1.key: $1.value}, worker_factory_info.pairIterator(),
                exists index.factorymap{$1.key}) + (index.factoryinfomap ?? {}),
            "appmap": index.appmap ?? {},
            "schememap": index.schememap ?? {},
            "appinfomap": (index.appinfomap ?? {}) + appinfomap,
            "failuremap": getFailureMap(unavailable, module_names + failure_modules),
        };
        *hash<string, hash<string, hash<auto>>> seeded_actions = index.actioninfomap;
        hash<string, bool> action_apps = (map {$1: True}, keys seeded_actions) ?? {};
        map action_apps{$1} = True, keys app_sources;
        hash<ProviderIndexInfo> rv = writeDataProviderIndexByApp(maps, keys action_apps, *hash<auto> sub (string app) {
            *hash<auto> actions = seeded_actions{app};
            foreach hash<auto> source in (app_sources{app}) {
                binary data = ReadOnlyFile::readBinaryFile(staging_dir + DirSep + source.file);
                if (data.size() != source.size || digest("sha256", data).toHex() != source.sha256) {
                    throw "PROVIDER-INDEX-WORKER-ERROR", sprintf("index worker metadata for app %y in %y is "
                        "corrupt", app, source.file);
                }
                actions += unpackMetadataCacheChunk(data).actioninfomap{app};
            }
            return actions;
        }, now_us() - start, {
            "factories": index.factorymap.size(),
            "apps": index.appmap.size(),
            "schemes": index.schememap.size(),
            "qualification": report,
            "type_info_mismatches": type_info_mismatches,
            "workers": worker_summary,
        } + getFailureSummary(maps.failuremap), opts.write_canonical_yaml);
        # removed before the result is returned, so that a failure to remove it is in the diagnostics of the build
        removeStagingDir(staging_dir);
        logFailures(maps.failuremap);
        return rv;
%endif
    }

    #! Returns an action of an app as described in an index worker's fragment
    /** @param staging_dir the build's staging directory
        @param app the app
        @param action the action
        @param fragment the fragment's file, size and digest
        @param fragment_actions the actions of the fragments read, by file

        @return the action in the self-contained form

        @throw PROVIDER-INDEX-WORKER-ERROR the fragment is corrupt or does not describe the action
    */
    private:internal static hash<auto> getFragmentAction(string staging_dir, string app, string action, hash<auto> fragment,
            reference<hash<string, *hash<auto>>> fragment_actions) {
        if (!fragment_actions.hasKey(fragment.file)) {
            binary data = ReadOnlyFile::readBinaryFile(staging_dir + DirSep + fragment.file);
            if (data.size() != fragment.size || digest("sha256", data).toHex() != fragment.sha256) {
                throw "PROVIDER-INDEX-WORKER-ERROR", sprintf("index worker metadata for app %y in %y is corrupt", app,
                    fragment.file);
            }
            fragment_actions{fragment.file} = unpackMetadataCacheChunk(data).actioninfomap{app};
        }
        *hash<auto> rv = fragment_actions{fragment.file}{action};
        if (!rv) {
            throw "PROVIDER-INDEX-WORKER-ERROR", sprintf("index worker metadata for app %y in %y does not describe "
                "action %y", app, fragment.file, action);
        }
        return rv;
    }

    #! Returns the first difference between two descriptions of an action in the self-contained form, if any
    /** The option type descriptions are compared as they describe their types, independently of the keys of the
        type tables they refer to
    */
    private:internal static *string getActionDifference(hash<auto> a, hash<auto> b) {
        if (*string rv = getTypeInfoDifference(a - "options", b - "options", "")) {
            return rv;
        }
        hash<auto> a_options = a.options ?? {};
        hash<auto> b_options = b.options ?? {};
        if (keys a_options != keys b_options) {
            return "options";
        }
        foreach hash<auto> i in (a_options.pairIterator()) {
            auto other = b_options{i.key};
            if (*string rv = getTypeInfoDifference(i.value - "type_info", other - "type_info",
                    ".options." + i.key)) {
                return rv;
            }
            ProviderIndexTypeGraphComparison comparison(i.value.type_info.type_graph ?? {},
                other.type_info.type_graph ?? {});
            if (*string rv = comparison.getDifference(i.value.type_info, other.type_info)) {
                return "options." + i.key + ".type_info." + rv;
            }
        }
    }

    #! Returns the error of a worker that failed outright, if any
    /** @param run the result of running the worker
        @param timeout_ms the worker timeout

        @return a description of the error, or @ref nothing if the worker reported a result, which can itself report
        discovery failures
    */
    private:internal static *string getWorkerRunError(hash<auto> run, int timeout_ms) {
        *hash<auto> result = run.result;
        if (*string error = run.error ?? result.error) {
            return error;
        }
        if (run.timed_out) {
            return sprintf("the worker did not finish within %d ms and was terminated", timeout_ms);
        }
        if (!result.report) {
            return sprintf("the worker exited with code %y without a result", run.exit_code);
        }
        # a worker whose apps or actions failed indexes the others and exits with 0
        if (run.exit_code != (result.report.failures ? 1 : 0)) {
            return sprintf("the worker exited with code %y", run.exit_code);
        }
    }

    #! Returns the worker batches for a build
    private:internal static list<hash<auto>> planWorkerBatches(hash<ProviderIndexCreateOptions> opts) {
        list<hash<auto>> batches = ();
        # as in a single-process build, registered factories are indexed only if environment modules are loaded
        bool collect_factories = opts.load_environment && getenv("QORE_DATA_PROVIDERS");
        code add = sub (list<hash<auto>> items) {
            batches += {
                "id": sprintf("w%d", batches.size() + 1),
                "items": items,
                "apps": opts.apps,
                "collect_factories": collect_factories,
            };
        };
        # the TypeScript app catalogue takes the longest to index, so its worker starts first; its module is also a
        # known factory module, and a worker that loads it loads the whole catalogue, so no other worker loads it
        list<string> modules = opts.load_known_factories ? sort(DataProvider::FactoryModuleList) : ();
        bool typescript_module = inlist("TypeScriptActionInterface", modules);
        if (typescript_module) {
            modules = select modules, $1 != "TypeScriptActionInterface";
        }
        if (opts.load_typescript_actions) {
            add(({"type": "typescript", "name": "TypeScriptActionInterface"},));
        } else if (typescript_module) {
            add(({"type": "module", "name": "TypeScriptActionInterface"},));
        }
        if (opts.load_environment && (*string providers = getenv("QORE_DATA_PROVIDERS"))) {
            map add(({"type": "environment", "name": $1},)), providers.split(PathSep), $1.val();
        }
        if (modules) {
            int size = opts.worker_batch_size > 0 ? opts.worker_batch_size : 1;
            list<hash<auto>> items = ();
            foreach string mod in (modules) {
                items += {"type": "module", "name": mod};
                if (items.size() == size) {
                    add(items);
                    items = ();
                }
            }
            if (items) {
                add(items);
            }
        }
        # apps registered by the modules that every worker loads are indexed even if no provider module is loaded
        if (!batches) {
            add(());
        }
        return batches;
    }

%ifndef NoProcess
    #! Runs one worker and returns the result of the run
    private:internal static hash<auto> runWorker(hash<auto> batch, list<string> command, string staging_dir, int timeout_ms,
            int generation) {
        string base = staging_dir + DirSep + batch.id;
        batch += {
            "staging_dir": staging_dir,
            "prefix": batch.id + "-",
            "result_path": base + "-result.msgpack",
        };
        hash<auto> run = {};
        date start = now_us();
        string err_path = base + "-stderr.log";
        try {
            string batch_path = base + "-batch.msgpack";
            writeFileAtomic(batch_path, packIndexData(batch));


            File out();
            out.open2(base + "-stdout.log", O_CREAT | O_TRUNC | O_WRONLY, 0600);
            File err();
            err.open2(err_path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
            # a worker is started and registered atomically, so cancelWorkers() cannot miss it
            Process p;
            {
                AutoLock al(worker_lock);
                if (cancel_generation != generation) {
                    throw "PROVIDER-INDEX-CANCELLED", "the index build was cancelled";
                }
                p = new Process(command[0], (command.size() > 1 ? command[1..] : ()) + batch_path, {
                    "stdout": out,
                    "stderr": err,
                    # The launching thread waits below for this worker. On Linux, bind its lifetime to that
                    # thread even when the builder crashes or is killed before cancelWorkers() can run.
                    "kill_on_parent_exit": HAVE_PROCESS_KILL_ON_PARENT_EXIT,
                });
                worker_processes{batch_path} = p;
            }
            on_exit defer_thread_cancel(sub () {
                AutoLock al(worker_lock);
                remove worker_processes{batch_path};
            });
            if (!p.wait(timeout_ms)) {
                run.timed_out = True;
                p.terminate();
                p.wait();
            }
            run.exit_code = p.exitCode();
        } catch (hash<ExceptionInfo> ex) {
            run.error = sprintf("cannot run the worker: %s: %s", ex.err, ex.desc);
        }
        if (is_file(batch.result_path)) {
            try {
                run.result = unpackIndexData(ReadOnlyFile::readBinaryFile(batch.result_path));
            } catch (hash<ExceptionInfo> ex) {
                run.error = sprintf("cannot read the worker result: %s: %s", ex.err, ex.desc);
            }
        }
        if (run.error || run.exit_code || run.timed_out || run.result.error) {
            run.stderr = getFileTail(err_path);
        }
        run.elapsed = now_us() - start;
        return run;
    }
%endif

    #! Returns the end of the given file for error reports
    private:internal static *string getFileTail(string path, int size = 8192) {
        try {
            # the tail can start in the middle of a character, so it is read without a check of its encoding
            ReadOnlyFile f(path, NOTHING, ENCODING_ERRORS_KEEP);
            int file_size = f.hstat().size;
            if (file_size > size) {
                f.setPos(file_size - size);
            }
            return f.read(-1);
        } catch (hash<ExceptionInfo> ex) {
            # the report is useful without the output
        }
    }

    #! Returns the default worker command: the current Qore interpreter running runIndexWorker()
    private:internal static list<string> getDefaultWorkerCommand() {
        *string qore;
%ifndef NoProcess
        if (HAVE_PROCESS_GETEXECUTABLEPATH) {
            try {
                string exe = Process::getExecutablePath();
                # a program embedding the Qore library is not a Qore interpreter
                if (basename(exe) =~ /^qore/) {
                    qore = exe;
                }
            } catch (hash<ExceptionInfo> ex) {
                # use the interpreter in the PATH
            }
        }
        qore = qore ?? Process::searchPath("qore");
%endif
        return (qore ?? "qore", "-l", "ProviderIndex", "-e",
            "exit(ProviderIndex::ProviderIndex::runIndexWorker(ARGV[0]));");
    }

    #! Sets the environment inherited by worker processes
    /** Workers start in index build mode, and the module path starts with the directory of the ProviderIndex
        module loaded here, so workers load the same modules

        @return the previous values of the environment variables set, to be restored with
        restoreWorkerEnvironment()
    */
    private:internal static hash<string, *string> setWorkerEnvironment() {
        hash<string, *string> rv = {
            ProviderIndexBuildEnvVar: getenv(ProviderIndexBuildEnvVar),
        };
        setenv(ProviderIndexBuildEnvVar, "1");
        if ((*string filename = get_module_hash().ProviderIndex.filename).val()) {
            string dir = dirname(filename);
            if (basename(dir) == "ProviderIndex") {
                dir = dirname(dir);
            }
            *string module_dir = getenv("QORE_MODULE_DIR");
            rv.QORE_MODULE_DIR = module_dir;
            setenv("QORE_MODULE_DIR", dir + (module_dir.val() ? PathSep + module_dir : ""));
        }
        return rv;
    }

    #! Restores the environment changed by setWorkerEnvironment()
    private:internal static restoreWorkerEnvironment(hash<string, *string> saved_env) {
        foreach hash<auto> i in (saved_env.pairIterator()) {
            if (exists i.value) {
                setenv(i.key, i.value);
            } else {
                unsetenv(i.key);
            }
        }
    }

    #! Returns a map of the names, paths, and file names of all loaded modules to their names
    private:internal static hash<string, string> getModuleNames() {
        hash<string, string> module_names;
        foreach hash<auto> mod in (get_module_hash().values()) {
            module_names{mod.name} = mod.name;
            if (mod.path.val()) {
                module_names{mod.path} = mod.name;
            }
            if (mod.filename.val()) {
                module_names{mod.filename} = mod.name;
            }
        }
        return module_names;
    }

    #! Removes the staging directory of a worker build
    private:internal static removeStagingDir(string dir) {
        # removed already
        if (!is_dir(dir)) {
            return;
        }
        try {
            Dir d();
            d.chdir(dir);
            map unlink(dir + DirSep + $1), d.listFiles();
            rmdir(dir);
        } catch (hash<ExceptionInfo> ex) {
            ProviderIndex::addIndexDiagnostic(ProviderIndexDiagnosticReason::StagingDirRemoveFailed);
            ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelWarn, "Unable to remove the index build staging directory %y: %s: %s", dir,
                ex.err, ex.desc);
        }
    }

    #! Try to load and initialize TypeScriptActionInterface
    private:internal static tryLoadTypeScriptActionInterface(
            DataProviderDiscoverySession discovery) {
        try {
            load_module("TypeScriptActionInterface");
        } catch (hash<ExceptionInfo> ex) {
            DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                "source", "load-typescript-actions",
                "TypeScriptActionInterface", ex.err, ex.desc, ex.arg,
                NOTHING, NOTHING, "TypeScriptActionInterface");
        }
    }

    #! Iterate all data provider factories and add them to the index
    private:internal static addDataProviderFactories(
            reference<hash<DataProviderIndexInfo>> index,
            DataProviderDiscoverySession discovery) {
         # Iterate all factories and add any new data providers
        foreach string factory in (DataProvider::listFactories()) {
            # get the factory object
            AbstractDataProviderFactory f = DataProvider::getFactory(factory);
            if (!f) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "factory", "lookup", factory,
                    "DATA-PROVIDER-FACTORY-LOOKUP-ERROR", sprintf(
                        "data provider factory %y is registered but cannot be returned",
                        factory));
                continue;
            }

            string factory_name = f.getName();
            if (index.factorymap{factory_name}) {
                # already registered
                continue;
            }

            # get the module name for the factory
            *string mod = Class::getClass(f).getModuleName();
            if (!mod) {
                DataProviderActionCatalog::reportDiscoveryFailure(discovery,
                    "factory", "publication", factory_name,
                    "DATA-PROVIDER-FACTORY-MODULE-MISSING", sprintf(
                        "data provider factory %y has no module name", factory_name));
                continue;
            }

            index.factorymap{factory_name} = mod;
            ProviderIndex::reportModuleDiagnostic(LoggerLevel::LevelDebug, "[module %y] Registered factory %y",
                mod, factory_name);
        }
    }
}
}
