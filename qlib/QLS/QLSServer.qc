# -*- mode: qore; indent-tabs-mode: nil -*-

/*  QLSServer.qc Copyright 2017 - 2026 Qore Technologies, s.r.o.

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

public namespace QLS {

#! LSP FileChangeType definition
public const FileChangeType = {
    "Created": 1,
    "Changed": 2,
    "Deleted": 3,
};

#! LSP TextDocumentSyncKind definition
public const TextDocumentSyncKind = {
    /**
     * Documents should not be synced at all.
     */
    "None": 0,

    /**
     * Documents are synced by always sending the full content
     * of the document.
     */
    "Full": 1,

    /**
     * Documents are synced by sending the full content on open.
     * After that only incremental updates to the document are
     * sent.
     */
    "Incremental": 2,
};

#! Semantic token type legend — indices must match C++ SemanticTokenType enum
public const SemanticTokenTypes = (
    "namespace",    # 0
    "type",         # 1
    "class",        # 2
    "enum",         # 3
    "interface",    # 4
    "struct",       # 5
    "typeParameter",# 6
    "parameter",    # 7
    "variable",     # 8
    "property",     # 9
    "enumMember",   # 10
    "function",     # 11
    "method",       # 12
    "keyword",      # 13
    "comment",      # 14
    "string",       # 15
    "number",       # 16
    "regexp",       # 17
    "operator",     # 18
    "decorator",    # 19
);

#! Semantic token modifier legend — bit indices must match C++ SemanticTokenModifier enum
public const SemanticTokenModifiers = (
    "declaration",    # bit 0
    "definition",     # bit 1
    "readonly",       # bit 2
    "static",         # bit 3
    "deprecated",     # bit 4
    "abstract",       # bit 5
    "async",          # bit 6
    "modification",   # bit 7
    "documentation",  # bit 8
    "defaultLibrary", # bit 9
);

#! Explicit astparser-to-LSP SymbolKind conversion table.
/** Most astparser kinds intentionally match their LSP counterparts, but
    @ref astparser::ASYK_TypeAlias "ASYK_TypeAlias" does not: LSP value 19 is
    Object, while a Qore typedef is represented as TypeParameter (26).
 */
public const LspDocumentSymbolKindMap = {
    string(ASTSymbolKind.File): 1,
    string(ASTSymbolKind.Module): 2,
    string(ASTSymbolKind.Namespace): 3,
    string(ASTSymbolKind.Package): 4,
    string(ASTSymbolKind.Class): 5,
    string(ASTSymbolKind.Method): 6,
    string(ASTSymbolKind.Property): 7,
    string(ASTSymbolKind.Field): 8,
    string(ASTSymbolKind.Constructor): 9,
    string(ASTSymbolKind.Enum): 10,
    string(ASTSymbolKind.Interface): 11,
    string(ASTSymbolKind.Function): 12,
    string(ASTSymbolKind.Variable): 13,
    string(ASTSymbolKind.Constant): 14,
    string(ASTSymbolKind.String): 15,
    string(ASTSymbolKind.Number): 16,
    string(ASTSymbolKind.Boolean): 17,
    string(ASTSymbolKind.Array): 18,
    string(ASTSymbolKind.TypeAlias): 26,
};

#! QLS LSP ServerCapabilities
public const ServerCapabilities = {
    /**
     * Defines how text documents are synced. Is either a detailed structure defining each notification or
     * for backwards compatibility the TextDocumentSyncKind number.
     *
     * Changes are sent incrementally, so large documents are not sent again for every edit.
     */
    "textDocumentSync": {
        "openClose": True,
        "change": TextDocumentSyncKind.Incremental,
        "save": {
            "includeText": False,
        },
    },

    /**
     * The server provides hover support.
     */
    "hoverProvider": True,

    /**
     * The server provides goto definition support.
     */
    "definitionProvider": True,

    /**
     * The server provides find references support.
     */
    "referencesProvider": True,

    /**
     * The server provides document symbol support.
     */
    "documentSymbolProvider": True,

    /**
     * The server provides workspace symbol support; the ranges of the locations of workspace symbols are resolved
     * with workspaceSymbol/resolve for clients that support it.
     */
    "workspaceSymbolProvider": {"resolveProvider": True},

    /**
     * The server provides completion support.
     */
    "completionProvider": {
        "resolveProvider": True,
        "triggerCharacters": (".", ":"),
    },

    /**
     * The server provides on-type formatting (auto-indent on Enter, auto-dedent on }).
     */
    "documentOnTypeFormattingProvider": {
        "firstTriggerCharacter": "}",
        "moreTriggerCharacter": ("\n",),
    },

    /**
     * The server provides document formatting support.
     */
    "documentFormattingProvider": True,

    /**
     * The server provides document highlight support.
     */
    "documentHighlightProvider": True,

    /**
     * The server provides signature help support.
     */
    "signatureHelpProvider": {
        "triggerCharacters": ("(", ","),
    },

    /**
     * The server provides folding range support.
     */
    "foldingRangeProvider": True,

    /**
     * The server provides selection range support.
     */
    "selectionRangeProvider": True,

    /**
     * The server provides go to type definition support.
     */
    "typeDefinitionProvider": True,

    /**
     * The server provides code lens support.
     */
    "codeLensProvider": {
        "resolveProvider": True,
    },

    /**
     * The server provides type hierarchy support.
     */
    "typeHierarchyProvider": True,

    /**
     * The server provides rename support.
     */
    "renameProvider": {
        "prepareProvider": True,
    },

    /**
     * The server provides go to implementation support.
     */
    "implementationProvider": True,

    /**
     * The server provides inlay hint support.
     */
    "inlayHintProvider": True,

    /**
     * The server provides call hierarchy support.
     */
    "callHierarchyProvider": True,

    /**
     * The server provides semantic tokens support.
     */
    "semanticTokensProvider": {
        "legend": {
            "tokenTypes": SemanticTokenTypes,
            "tokenModifiers": SemanticTokenModifiers,
        },
        "full": {
            "delta": True,
        },
        "range": True,
    },

    /**
     * The server provides code action support.
     */
    "codeActionProvider": {
        "codeActionKinds": ("quickfix", "source.sortImports", "source"),
    },

    /**
     * The server provides linked editing of the occurrences of local variables and parameters.
     */
    "linkedEditingRangeProvider": True,

    /**
     * The server provides the local variables and parameters to show inline while debugging.
     */
    "inlineValueProvider": True,

    /**
     * The server provides formatting of a range of a document.
     */
    "documentRangeFormattingProvider": True,

    /**
     * The server provides go to declaration support; declarations are definitions in Qore.
     */
    "declarationProvider": True,

    /**
     * The server provides links for the files of module and include directives.
     */
    "documentLinkProvider": {
        "resolveProvider": False,
    },

    /**
     * Workspace-specific server capabilities: all workspace folders are indexed, and folders added to or removed
     * from the workspace are indexed or removed.
     */
    "workspace": {
        "workspaceFolders": {
            "supported": True,
            "changeNotifications": True,
        },
        # the directives that refer to renamed Qore files are updated
        "fileOperations": {
            "willRename": {
                "filters": (
                    {
                        "scheme": "file",
                        "pattern": {
                            "glob": "**/*.{q,ql,qc,qm,qr,qtest,qclass,qconn,qwf,qsd,qfd,qjob,qconst,qsm,qstep,qmc}",
                            "matches": "file",
                        },
                    },
                ),
            },
        },
    },
};

#! QLS - Language Server Protocol server implementation for Qore.
public class QLSServer {
    private {
        #! LSP header and content parts delimiter
        const LSP_PART_DELIMITER = "\r\n";

        #! MIN log level
        const LOGLEVEL_MIN = 0;

        #! MAX log level
        const LOGLEVEL_MAX = 2;

        #! Whether QLS has been initialized ("initialize" method called).
        bool initialized = False;

        #! Whether client is fully initialized ("initialized" method called).
        bool clientInitialized = False;

        #! Whether QLS has been shut down ("shutdown" method called).
        bool shutdown = False;

        # Whether the main loop should still run (or QLS should quit).
        bool running = True;

        # Exit code to use when quitting
        int exitCode = 0;

        #! PID of parent process
        *int parentProcessId;

        #! JSON-RPC version string (ex. "2.0")
        string jsonRpcVer = "2.0";

        #! Workspace root URI (ex. "file:///home/user/projects/lorem").
        /** See Document::getFileUriPrefix()
            See Document::getFileUri()
         */
        string rootUri;

        #! Workspace root path (ex. "/home/user/projects/lorem")
        string rootPath;

        #! Paths of the workspace folders; all are indexed (rootPath is the first one)
        list<string> workspaceRoots = ();

        #! Client capabilities
        hash<auto> clientCapabilities;

        #! Client configuration
        hash<auto> clientConfig;

        #! Whether to log QLS operations.
        bool logging = PlatformOS != "Windows";

        #! Whether to append to the log file.
        bool appendToLog = True;

        #! Logging verbosity. Only messages with this level or lower will be logged.
        int logVerbosity = 0;

        #! Log file
        string logFile;

        #! Additional messages that need to be sent to the client.
        list<auto> messagesToSend = ();

        #! Map of JSON-RPC methods
        hash<auto> methodMap;

        #! Open text documents. Hash keys are document URIs.
        hash<auto> documents;

        #! Symbol indexes of the Qore files in the current workspace that are not open; hash keys are URIs
        hash<string, FileIndex> workspaceIndex = {};

        #! Symbol indexes of the standard Qore modules; hash keys are URIs
        hash<string, FileIndex> stdModuleIndex = {};

        #! Standard Qore module URIs; files are indexed lazily from this list
        list<string> stdModuleUris = ();

        #! Whether standard module sources have been indexed into stdModuleIndex
        bool stdModuleIndexLoaded = False;

        #! Options for finding workspace and standard module files; set from the initialization options
        hash<Files::FileScanOptions> scanOptions = <Files::FileScanOptions>{};

        #! Syntax trees of indexed files parsed for requests
        DocumentCache treeCache();

        #! Class graph of the indexed files; built when needed and discarded when an index changes
        *hash<ClassGraph> indexedClassGraph;

        #! Cached class graph for workspaceIndex only (rebuilt when workspaceIndex changes)
        *hash<ClassGraph> workspaceClassGraph;

        #! Cached load-graph metadata for workspaceIndex only (without stdModuleIndex)
        *hash<auto> indexedLoadGraph;

        #! Cached load-graph metadata for workspaceIndex + stdModuleIndex
        *hash<auto> indexedLoadGraphWithStd;

        #! Cached combined load-graph (indexed + open documents) without stdModuleIndex
        *hash<auto> cachedUniverseLoadGraph;

        #! Cached combined load-graph (indexed + open documents) with stdModuleIndex
        *hash<auto> cachedUniverseLoadGraphWithStd;

        #! Cached map from open document URI to shadowed workspace URI(s) removed on didOpen (symlink/escaped alias)
        hash<string, list<string>> openShadowedWorkspaceUris = {};

        #! Cached combined ClassGraph (indexed + open documents) without stdModuleIndex
        *hash<ClassGraph> cachedCombinedClassGraph;

        #! Cached combined ClassGraph (indexed + open documents) with stdModuleIndex
        *hash<ClassGraph> cachedCombinedClassGraphWithStd;

        #! Cached top-level/global decls by bare name for workspaceIndex
        *hash<string, hash<string, bool>> cachedWorkspaceDeclsByBare;

        #! Cached top-level/global decls by bare name for workspaceIndex + stdModuleIndex
        *hash<string, hash<string, bool>> cachedAllDeclsByBare;

        #! Cached reachable candidates {openUris, indexes} keyed by seed+scope+std (invalidated on open-doc or index change)
        hash<string, hash<auto>> cachedReachableBySeed = {};

        #! Cached forward-reachable URIs keyed by inStd|uri (invalidated on open-doc or index change)
        hash<string, list<string>> cachedFwdByUri = {};

        #! URIs of ignored documents
        hash<auto> ignoredUris;

        #! Builtin metadata from qpp .meta.json + reflection (may be NOTHING if loading fails)
        *hash<QoreApiMetadata::NamespaceInfo> builtinMetadata;

        #! Fast lookup: unqualified name → list of metadata entries
        hash<string, list<hash<auto>>> metaByName;

        #! Fast lookup: fully qualified name → metadata entry
        hash<string, hash<auto>> metaByQualifiedName;

        #! Fast lookup: class name → ClassInfo
        hash<string, hash<auto>> metaClassByName;

        #! Single-char prefix index: lowercased first char → list of names
        hash<string, list<string>> metaPrefixIndex;

        #! Resolves expressions to builtin symbols and types (NOTHING if metadata loading fails)
        *BuiltinResolver builtinResolver;

        #! Process-local cache for immutable standard module URI lists and lazily built symbol indexes
        /** Filled only by code for which keepsIndexes() is True
        */
        static hash<auto> stdModuleIndexCache = {};

        #! Process-local cache for immutable builtin metadata and lookup indexes
        /** Filled only by code for which keepsIndexes() is True
        */
        static hash<auto> builtinMetadataCache = {};

        #! Whether files are indexed between requests instead of before responding to requests; set by main()
        bool backgroundIndexing = False;

        #! Whether builtin metadata is loaded on a background thread during initialize; set by main()
        bool asyncMetadataLoading = False;

        #! Cache key for builtin metadata currently loading in the background
        *string pendingMetadataCacheKey;

        #! Tracks an in-flight background metadata load so main() exits cleanly
        Counter metadataLoadingCounter(0);

        #! Workspace files waiting to be indexed in the background
        list<string> pendingWorkspaceFiles = ();

        #! Standard module files waiting to be indexed in the background
        list<string> pendingStdFiles = ();

        #! Standard module indexes built so far; published to the shared cache when all files are indexed
        hash<string, FileIndex> stdIndexPartial = {};

        #! The number of files queued for background indexing since background indexing last finished
        int indexQueued = 0;

        #! The number of queued files that have been indexed
        int indexDone = 0;

        #! The progress token of the current background indexing, if the client supports progress reports
        *string progressToken;

        #! The ID of the pending window/workDoneProgress/create request
        *string progressRequestId;

        #! Whether progress is being reported with progressToken
        bool progressActive = False;

        #! The last percentage reported
        int progressPercent = -1;

        #! The number of progress tokens created
        int progressCount = 0;

        #! The connection used by main()
        *LspConnection connection;

        #! Requests that have been read and not yet answered; keys are JSON-encoded request IDs
        hash<string, bool> pendingRequests = {};

        #! Pending requests that the client has cancelled; keys are JSON-encoded request IDs
        hash<string, bool> cancelledRequests = {};

        #! Protects pendingRequests and cancelledRequests, which the message reader thread updates
        Mutex requestLock();

        #! The JSON-encoded ID of the request being processed
        *string currentRequestKey;

        #! The client's name from the initialize request, if sent
        *string clientName;

        #! The diagnostics mode: \c "qore" checks standalone scripts with the Qore parser, \c "syntax" only reports
        #! syntax errors of the syntax tree
        string diagnosticsMode = "qore";

        #! The Qore executable used to check scripts; the interpreter running the server if not set
        *string qoreExecutable;

        #! The diagnostics of the last Qore check of each open document: \c version, \c textHash, and \c diagnostics keys
        hash<string, hash<auto>> qoreDiagnostics = {};

        #! URIs for which workspace/diagnostic previously returned non-empty diagnostics
        /** Used to send a clearing report when a file becomes clean, even for clients (such as Eclipse LSP4E) that
            do not send \c previousResultIds in \c workspace/diagnostic requests.
        */
        hash<string, bool> reportedWorkspaceDiagnostics = {};

        #! Whether the client pulls diagnostics; if not, they are published
        bool pullDiagnostics = False;

        #! Whether the client resolves the ranges of workspace symbols with workspaceSymbol/resolve
        bool resolveWorkspaceSymbolRanges = False;

        #! The number of diagnostic refresh requests sent, for request IDs
        int diagnosticRefreshCount = 0;

        #! The last semantic tokens returned for each open document: \c resultId and \c data keys
        hash<string, hash<auto>> semanticTokensResults = {};

        #! The number of semantic token results returned, for result IDs
        int semanticTokensResultCount = 0;
    }

    private:internal {
        #! Lock protecting standard module index cache initialization
        static Mutex stdModuleIndexCacheMutex();

        #! Lock protecting builtin metadata cache initialization
        static Mutex builtinMetadataCacheMutex();

        #! The log file; a File object can be written from any thread, unlike a stream
        *File logFh;
    }

    constructor() {
        logFile = getDefaultLogFilePath();
        prepareLogFile(logFile);
        initMethodMap();
    }

    private:internal string getDefaultLogFilePath() {
        if (PlatformOS == "Windows") {
            *string appdata = getenv("APPDATA");
            return (appdata ?? ".") + DirSep + "QLS" + DirSep + "qls.log";
        } else {
            *string home = getenv("HOME");
            return (home ?? "/tmp") + DirSep + ".qls.log";
        }
    }

    private:internal prepareLogFile(string logFilePath, bool force = False) {
        if (logging || force) {
            # prepare the log directory
            Dir d();
            if (!d.chdir(dirname(logFilePath))) {
                try {
                    d.create(mode: 0755);
                } catch (hash<ExceptionInfo> ex) {
                    return;
                }
            }

            # check if the log file can be opened and truncate it if appending is turned off
            try {
                File f();
                f.open2(logFile, O_CREAT | O_WRONLY | (appendToLog ? O_APPEND : O_TRUNC));
                logFh = f;
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }

    private:internal log(int verbosity, string fmt, ...) {
        if (logFh && verbosity <= logVerbosity) {
            string str = sprintf("%s: ", format_date("YYYY-MM-DD HH:mm:SS", now()));
            logFh.write(vsprintf(str + fmt + "\n", argv));
        }
    }

    private:internal error(string fmt, ...) {
        string msg = vsprintf(fmt, argv);
        log(0, "%s", msg);
        stderr.print("ERROR: " + msg + "\n");
        exit(1);
    }

    private:internal *string validateRequest(hash<auto> request) {
        if (!request.hasKey("jsonrpc")) {
            return ErrorResponse::invalidRequest(request, "Missing 'jsonrpc' attribute");
        }
        if (!request.hasKey("method")) {
            return ErrorResponse::invalidRequest(request, "Missing 'method' attribute");
        }
        return NOTHING;
    }

    private:internal initMethodMap() {
        methodMap = {
            # General methods
            "initialize": \meth_initialize(),
            "initialized": \meth_initialized(),
            "shutdown": \meth_shutdown(),
            "exit": \meth_exit(),
            "$/cancelRequest": \meth_cancelRequest(),

            # Workspace methods
            "workspace/didChangeConfiguration": \meth_ws_didChangeConfiguration(),
            "workspace/didChangeWatchedFiles": \meth_ws_didChangeWatchedFiles(),
            "workspace/symbol": \meth_ws_symbol(),
            "workspaceSymbol/resolve": \meth_wsSymbol_resolve(),
            "workspace/diagnostic": \meth_ws_diagnostic(),
            "workspace/didChangeWorkspaceFolders": \meth_ws_didChangeWorkspaceFolders(),
            "workspace/willRenameFiles": \meth_ws_willRenameFiles(),
            "textDocument/diagnostic": \meth_td_diagnostic(),

            # Document methods
            "textDocument/didOpen": \meth_td_didOpen(),
            "textDocument/didChange": \meth_td_didChange(),
            "textDocument/willSave": \meth_td_willSave(),
            "textDocument/willSaveWaitUntil": \meth_td_willSaveWaitUntil(),
            "textDocument/didSave": \meth_td_didSave(),
            "textDocument/didClose": \meth_td_didClose(),
            "textDocument/hover": \meth_td_hover(),
            "textDocument/references": \meth_td_references(),
            "textDocument/documentSymbol": \meth_td_documentSymbol(),
            "textDocument/definition": \meth_td_definition(),
            "textDocument/completion": \meth_td_completion(),
            "completionItem/resolve": \meth_completionItem_resolve(),
            "textDocument/onTypeFormatting": \meth_td_onTypeFormatting(),
            "textDocument/formatting": \meth_td_formatting(),
            "textDocument/documentHighlight": \meth_td_documentHighlight(),
            "textDocument/signatureHelp": \meth_td_signatureHelp(),
            "textDocument/foldingRange": \meth_td_foldingRange(),
            "textDocument/selectionRange": \meth_td_selectionRange(),
            "textDocument/typeDefinition": \meth_td_typeDefinition(),
            "textDocument/codeLens": \meth_td_codeLens(),
            "codeLens/resolve": \meth_codeLens_resolve(),
            "textDocument/prepareTypeHierarchy": \meth_td_prepareTypeHierarchy(),
            "typeHierarchy/supertypes": \meth_typeHierarchy_supertypes(),
            "typeHierarchy/subtypes": \meth_typeHierarchy_subtypes(),
            "textDocument/prepareRename": \meth_td_prepareRename(),
            "textDocument/rename": \meth_td_rename(),
            "textDocument/implementation": \meth_td_implementation(),
            "textDocument/inlayHint": \meth_td_inlayHint(),
            "textDocument/prepareCallHierarchy": \meth_td_prepareCallHierarchy(),
            "callHierarchy/incomingCalls": \meth_callHierarchy_incomingCalls(),
            "callHierarchy/outgoingCalls": \meth_callHierarchy_outgoingCalls(),
            "textDocument/semanticTokens/full": \meth_td_semanticTokensFull(),
            "textDocument/semanticTokens/range": \meth_td_semanticTokensRange(),
            "textDocument/codeAction": \meth_td_codeAction(),
            # Qore has no declarations that are separate from definitions
            "textDocument/declaration": \meth_td_definition(),
            "textDocument/documentLink": \meth_td_documentLink(),
            "textDocument/rangeFormatting": \meth_td_rangeFormatting(),
            "textDocument/linkedEditingRange": \meth_td_linkedEditingRange(),
            "textDocument/inlineValue": \meth_td_inlineValue(),
            "textDocument/semanticTokens/full/delta": \meth_td_semanticTokensDelta(),
        };
    }


    #=================
    # Main logic
    #=================

    #! Runs the main JSON-RPC server loop
    /** Messages are read by a background thread, so that \c $/cancelRequest notifications can cancel requests
        that are being processed.  Workspace and standard module files are indexed one at a time while no message
        is waiting, so requests are answered while the workspace is being indexed; progress is reported to clients
        that support it.

        @param conn the connection to use; if not given, the process's standard input and output are used

        @return the exit code (0 for normal shutdown, 1 for error)
    */
    public int main(*LspConnection conn) {
        connection = conn ?? new LspConnection();
        backgroundIndexing = True;
        asyncMetadataLoading = True;

        Queue messages();
        Counter readerRunning(1);
        background readMessages(connection, messages, readerRunning);

        while (running) {
            if (!messages.size() && indexPendingFile()) {
                sendQueuedMessages();
                continue;
            }

            # read JSON-RPC request
            hash<auto> received = messages.get();
            list<auto> responses;
            if (received.error) {
                # Normal shutdown when stdin closes (ex: client exit)
                if (received.error == "EOF") {
                    running = False;
                    exitCode = 0;
                    break;
                }
                responses = (ErrorResponse::internalError(jsonRpcVer, received.error),);
            } else if (!received.msg) {
                responses = (ErrorResponse::internalError(jsonRpcVer, "no message received"),);
            } else {
                responses = handleRequest(received.msg);
            }

            # send back response if any
            if (!sendMessages(responses)) {
                break;
            }
            sendQueuedMessages();
        }

        # the reader stops after reading the exit notification or the end of the input
        readerRunning.waitForZero();
        metadataLoadingCounter.waitForZero();
        return exitCode;
    }

    #! Records a request that has been read and not yet answered, so that the client can cancel it
    /** The message reader of main() calls this method; applications that read messages themselves and call
        handleRequest() from another thread can call it to support cancellation.

        @param id the request ID
    */
    registerRequest(auto id) {
        AutoLock al(requestLock);
        pendingRequests{make_json(id)} = True;
    }

    #! Cancels a request that has been read and not yet answered
    /** A cancelled request that has not been started is answered with a \c RequestCancelled error; a request
        that is being processed stops at the next file that it would search and is answered with the same error.

        @param id the request ID

        @return @ref True if the request was pending; @ref False if it is unknown or has already been answered
    */
    bool cancelRequest(auto id) {
        AutoLock al(requestLock);
        string key = make_json(id);
        if (!pendingRequests{key}) {
            return False;
        }
        cancelledRequests{key} = True;
        return True;
    }

    #! Returns @ref True if the request with the given key has been cancelled
    private:internal bool isCancelled(string key) {
        AutoLock al(requestLock);
        return cancelledRequests{key} ?? False;
    }

    #! Forgets a request that has been answered
    private:internal finishRequest(string key) {
        defer_thread_cancel(sub () {
            AutoLock al(requestLock);
            remove pendingRequests{key};
            remove cancelledRequests{key};
        });
    }

    #! Ends the current request if the client has cancelled it
    /** Called between files in operations that search many files.

        @throw QLS-REQUEST-CANCELLED the client has cancelled the request
    */
    private:internal checkCancelled() {
        if (currentRequestKey && isCancelled(currentRequestKey)) {
            throw "QLS-REQUEST-CANCELLED", sprintf("request %s was cancelled", currentRequestKey);
        }
    }

    #! Reads messages for main() until the input ends or the exit notification is read
    private:internal readMessages(LspConnection conn, Queue messages, Counter running) {
        on_exit {
            running.dec();
        }
        try {
            while (True) {
                hash<auto> received = conn.receive();
                bool exitMsg;
                if (received.msg) {
                    auto msg;
                    try {
                        msg = parse_json(received.msg);
                    } catch (hash<ExceptionInfo> ex) {
                        # invalid JSON is answered by the main loop
                    }
                    if (msg.typeCode() == NT_HASH) {
                        if (msg.method == "$/cancelRequest") {
                            if (exists msg.params.id) {
                                cancelRequest(msg.params.id);
                            }
                        } else if (msg.method && exists msg.id) {
                            registerRequest(msg.id);
                        }
                        exitMsg = msg.method == "exit" && !msg.hasKey("id") && msg.hasKey("jsonrpc");
                    }
                }
                messages.push(received);
                if (received.error == "EOF" || exitMsg) {
                    break;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(0, "ERROR: reading messages failed: %s", get_exception_string(ex));
            messages.push({"error": "EOF"});
        }
    }

    #! Sends the messages queued by request handlers and background indexing
    #! Sends string messages over the connection; returns @ref False if the client pipe has closed
    private:internal bool sendMessages(list<auto> msgs) {
        foreach auto msg in (msgs) {
            if (msg.typeCode() != NT_STRING) {
                continue;
            }
            try {
                connection.send(msg);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "FILE-WRITE-ERROR") {
                    log(1, "client closed output pipe during write; exiting cleanly");
                    running = False;
                    exitCode = 0;
                    return False;
                }
                rethrow;
            }
        }
        return True;
    }

    private:internal sendQueuedMessages() {
        sendMessages(takeQueuedMessages());
    }

    #! Sets whether files are indexed between requests
    /** main() enables background indexing.  Applications that call handleRequest() themselves can enable it
        before the \c initialize request and call indexPendingFile() while no request is waiting, and send the
        messages returned by takeQueuedMessages() to the client.

        Background indexing starts after the client's \c initialized notification.  Without background
        indexing, files are indexed before \c initialize and workspace folder changes are answered.

        @param enable @ref True to index files between requests
    */
    setBackgroundIndexing(bool enable) {
        backgroundIndexing = enable;
    }

    #! Indexes the next file waiting for background indexing
    /** Workspace files are indexed first, with progress reports for clients that support them; standard module
        files follow.

        @return @ref True if a file was indexed; @ref False if no file is waiting or the client has not sent the
        \c initialized notification yet
    */
    bool indexPendingFile() {
        if (!clientInitialized || !indexPending()) {
            return False;
        }
        indexNextFile();
        return True;
    }

    #! Returns the notifications and requests for the client queued by the server, and removes them from the queue
    /** Messages are only returned after the client's \c initialized notification.

        @return JSON-RPC messages to send to the client in the order returned
    */
    list<string> takeQueuedMessages() {
        if (!initialized || !clientInitialized || !messagesToSend) {
            return ();
        }
        list<string> ret = messagesToSend;
        messagesToSend = ();
        return ret;
    }

    #! Handles a response from the client to a request sent by the server
    private:internal handleClientResponse(hash<auto> response) {
        if (progressRequestId && response.id == progressRequestId) {
            delete progressRequestId;
            if (response.error) {
                log(0, "client refused the indexing progress token: %y", response.error);
                return;
            }
            # the token can only be used after the client has created it
            if (pendingWorkspaceFiles) {
                progressActive = True;
                progressPercent = -1;
                queueProgress({"kind": "begin", "title": "Indexing Qore files", "cancellable": False,
                    "percentage": getIndexPercentage()});
            }
            return;
        }
        log(1, "ignoring response from the client: %y", response);
    }

    #! Returns @ref True if files are waiting to be indexed in the background
    private:internal bool indexPending() {
        return pendingWorkspaceFiles || pendingStdFiles;
    }

    #! Returns the percentage of the workspace files queued for background indexing that have been indexed
    private:internal int getIndexPercentage() {
        return indexQueued ? (indexDone * 100 / indexQueued) : 100;
    }

    #! Queues a $/progress notification for the indexing progress token
    private:internal queueProgress(hash<auto> value) {
        push messagesToSend, make_json({
            "jsonrpc": jsonRpcVer,
            "method": "$/progress",
            "params": {"token": progressToken, "value": value},
        });
    }

    #! Asks the client to create a progress token for background indexing, if it supports progress reports
    private:internal startIndexingProgress() {
        if (!backgroundIndexing || !pendingWorkspaceFiles || progressActive || progressRequestId
                || !clientCapabilities.window.workDoneProgress) {
            return;
        }
        ++progressCount;
        progressToken = sprintf("qls-indexing-%d", progressCount);
        progressRequestId = sprintf("qls-progress-%d", progressCount);
        push messagesToSend, make_json({
            "jsonrpc": jsonRpcVer,
            "id": progressRequestId,
            "method": "window/workDoneProgress/create",
            "params": {"token": progressToken},
        });
    }

    #! Reports the progress of indexing the workspace files in the background
    private:internal reportIndexingProgress() {
        if (!pendingWorkspaceFiles) {
            if (progressActive) {
                queueProgress({"kind": "end", "message": sprintf("%d files indexed", indexDone)});
                progressActive = False;
            }
            indexQueued = 0;
            indexDone = 0;
            return;
        }
        if (!progressActive) {
            return;
        }
        int percentage = getIndexPercentage();
        if (percentage != progressPercent) {
            progressPercent = percentage;
            queueProgress({"kind": "report", "message": sprintf("%d/%d files", indexDone, indexQueued),
                "percentage": percentage});
        }
    }

    #! Indexes the next file waiting for background indexing
    private:internal indexNextFile() {
        if (pendingWorkspaceFiles) {
            string uri = shift pendingWorkspaceFiles;
            # the file can have been opened, or its folder removed from the workspace, since it was queued
            if (!documents{uri} && !workspaceIndex{uri} && getWorkspaceRoot(Document::getFilePath(uri))) {
                *FileIndex index = indexFile(uri);
                if (index) {
                    workspaceIndex{uri} = index;
                    invalidateIndexCaches();
                }
            }
            ++indexDone;
            reportIndexingProgress();
            if (!pendingWorkspaceFiles) {
                log(0, "background indexing of workspace files done; %d workspace files indexed",
                    workspaceIndex.size());
                queueStdModules();
                # the workspace diagnostics include the syntax errors of the indexed files
                refreshWorkspaceDiagnostics();
            }
        } else {
            string uri = shift pendingStdFiles;
            if (!stdModuleIndexLoaded) {
                *FileIndex index = indexFile(uri);
                if (index) {
                    stdIndexPartial{uri} = index;
                }
                if (!pendingStdFiles) {
                    publishStdModuleIndex();
                }
            }
        }
    }

    #! Queues the standard module files for background indexing if they are not indexed yet
    private:internal queueStdModules() {
        if (stdModuleIndexLoaded) {
            return;
        }
        {
            AutoLock al(stdModuleIndexCacheMutex);
            if (exists stdModuleIndexCache.index) {
                setStdModuleIndex(stdModuleIndexCache.index);
                return;
            }
        }
        pendingStdFiles = select stdModuleUris, !stdIndexPartial{$1};
    }

    #! Returns True if what the calling code builds is kept for every server in the process
    /** What sandboxed or restricted code builds belongs to its sandbox and has only what this code can see, so it is
        used by the server of this code alone (qore#10220)
    */
    private:internal static bool keepsIndexes() {
        return SandboxManager::isProcessWideRegistrationAllowed() && !SandboxManager::recordsCreationProvenance();
    }

    #! Publishes the standard module index built in stdIndexPartial to the process-wide cache
    private:internal publishStdModuleIndex() {
        if (!QLSServer::keepsIndexes()) {
            setStdModuleIndex(stdIndexPartial);
        } else {
            AutoLock al(stdModuleIndexCacheMutex);
            if (!exists stdModuleIndexCache.index) {
                stdModuleIndexCache.index = stdIndexPartial;
            }
            setStdModuleIndex(stdModuleIndexCache.index);
        }
        stdIndexPartial = {};
        log(0, "%d standard module files indexed", stdModuleIndex.size());
    }

    #! Handles a single JSON-RPC request message and returns the response(s).
    /** @param msg the raw JSON-RPC message string
        @return a list of JSON-RPC response strings to send back (may be empty for notifications)
    */
    softlist<auto> handleRequest(string msg) {
        syncBuiltinMetadata();

        # parse the request
        auto request;
        try {
            request = parse_json(msg);
        } catch (hash<ExceptionInfo> ex) {
            log(0, "invalid JSON received: %s: %s", ex.err, ex.desc);
            return ErrorResponse::parseError(jsonRpcVer, sprintf("%s: %s", ex.err, ex.desc));
        }

        # validate request
        if (request.typeCode() != NT_HASH) {
            return ErrorResponse::invalidRequest({"received": msg, "jsonrpc": jsonRpcVer},
                "Invalid JSON-RPC request");
        }

        # responses to requests sent by the server
        if (!request.hasKey("method") && request.hasKey("id")
                && (request.hasKey("result") || request.hasKey("error"))) {
            handleClientResponse(request);
            return NOTHING;
        }

        *string validation = validateRequest(request);
        if (validation) {
            return validation;
        }

        # Before initialization only requests get a response. The reader stops at an exit
        # notification, so the main loop must stop there too.
        if (!initialized) {
            if (!request.hasKey("id")) {
                return request.method == "exit" ? meth_exit(request) : NOTHING;
            }
            if (request.method != "initialize") {
                finishRequest(make_json(request.id));
                return ErrorResponse::notInitialized(request);
            }
        }

        # check that the method exists
        if (!methodMap.hasKey(request.method)) {
            if (request.id) {
                return ErrorResponse::methodNotFound(request);
            } else { # it's notification -> ignore
                return NOTHING;
            }
        }

        # requests that the client has cancelled before they were started are not processed
        *string key = exists request.id ? make_json(request.id) : NOTHING;
        if (key) {
            if (isCancelled(key)) {
                finishRequest(key);
                return ErrorResponse::requestCancelled(request);
            }
            currentRequestKey = key;
        }
        on_exit {
            if (key) {
                finishRequest(key);
                delete currentRequestKey;
            }
        }

        # An exit request cannot stop the loop: the reader waits for an exit notification.
        if (request.method == "exit" && request.hasKey("id")) {
            return ErrorResponse::invalidRequest(request, "exit must be a notification");
        }

        # call appropriate method
        try {
            softlist<auto> responses = methodMap{request.method}(request);
            return responses;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "QLS-REQUEST-CANCELLED") {
                log(1, "request %s cancelled in method '%s'", key, request.method);
                return exists request.id ? ErrorResponse::requestCancelled(request) : NOTHING;
            }
            log(0, "unhandled exception in method '%s': %s: %s", request.method, ex.err, ex.desc);
            if (exists request.id) {
                return ErrorResponse::requestInternalError(request, sprintf("%s: %s", ex.err, ex.desc));
            }
            return NOTHING;
        }
    }


    #=================
    # Parsing
    #=================

    private:internal parseFilesInWorkspace() {
        if (!workspaceRoots) {
            log(0, "WARNING: no workspace folders - workspace files will not be parsed");
            return;
        }
        map indexWorkspaceRoot($1), workspaceRoots;
    }

    #! Adds a workspace folder; it is indexed by the caller
    /** @param uri the URI of the folder

        @return the path of the folder, or @ref nothing if it is not a local folder or is already a workspace folder
    */
    private:internal *string addWorkspaceRoot(string uri) {
        if (uri !~ /^file:\//) {
            log(0, "WARNING: ignoring workspace folder that is not a local directory: %y", uri);
            return NOTHING;
        }
        string path = regex_subst(Document::getFilePath(uri), "(.)/+$", "$1");
        if (workspaceRoots.contains(path)) {
            return NOTHING;
        }
        push workspaceRoots, path;
        if (!rootPath) {
            rootPath = path;
            rootUri = Document::getFileUri(path);
        }
        return path;
    }

    #! Indexes the Qore files in a workspace folder
    private:internal indexWorkspaceRoot(string root) {
        # find all Qore files in the workspace
        list<string> qoreFiles;
        list<string> skippedFiles;
        try {
            qoreFiles = Files::find_qore_files(root, scanOptions, \skippedFiles);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DIR-READ-FAILURE") {
                log(0, "WARNING: root path scanning failed: %s", get_exception_string(ex));
                push messagesToSend, Notification::showMessage(
                    jsonRpcVer,
                    MessageType.Warning,
                    "An error happened during reading of workspace root, therefore Qore IntelliSense features might "
                        "not work fully. "
                        "Please check that the workspace does not contain any invalid symlinks or other invalid "
                        "files or directories.");
                return;
            }
            if (ex.err == "WORKSPACE-PATH-ERROR") {
                log(0, "WARNING: error processing root path: %s", get_exception_string(ex));
                push messagesToSend, Notification::showMessage(
                    jsonRpcVer,
                    MessageType.Warning,
                    "Could not open workspace root. Some Qore IntelliSense features might not work fully. "
                        "Please check that the workspace does not contain any invalid symlinks or other invalid "
                        "files or directories.");
                return;
            }
            rethrow;
        }
        if (skippedFiles) {
            log(0, "skipped %d workspace files larger than %d bytes: %Y", skippedFiles.size(),
                scanOptions.maxFileSize, skippedFiles);
        }

        # create a list of file URIs encoded like the URIs of documents opened by the client
        qoreFiles = map Document::getFileUri($1), qoreFiles;
        log(1, "qore files in workspace folder %y: %Y", root, qoreFiles);

        if (backgroundIndexing) {
            pendingWorkspaceFiles += qoreFiles;
            indexQueued += qoreFiles.size();
            log(0, "queued %d files in workspace folder %y for background indexing", qoreFiles.size(), root);
            return;
        }

        # measure start time
        date start = now_us();

        # index everything; syntax trees are released after indexing and parsed again when needed; open documents
        # and files in nested workspace folders that are already indexed are skipped
        int count = 0;
        foreach string uri in (qoreFiles) {
            if (documents{uri} || workspaceIndex{uri}) {
                continue;
            }
            *FileIndex index = indexFile(uri);
            if (index) {
                workspaceIndex{uri} = index;
                ++count;
            }
        }
        invalidateIndexCaches();

        # measure end time
        date end = now_us();
        log(0, "indexing of %d files in workspace folder %y took: %y; %d workspace files indexed", count, root,
            end - start, workspaceIndex.size());
    }

    #! Removes a workspace folder and the index of its files that are not in another workspace folder
    private:internal removeWorkspaceRoot(string uri) {
        if (uri !~ /^file:\//) {
            return;
        }
        string root = regex_subst(Document::getFilePath(uri), "(.)/+$", "$1");
        if (!workspaceRoots.contains(root)) {
            log(1, "removed workspace folder %y was not indexed", root);
            return;
        }
        workspaceRoots = select workspaceRoots, $1 != root;
        if (root == rootPath) {
            rootPath = workspaceRoots[0] ?? "";
            rootUri = rootPath ? Document::getFileUri(rootPath) : "";
        }
        int count = 0;
        foreach string fileUri in (keys workspaceIndex) {
            string path = Document::getFilePath(fileUri);
            if (path.equalPartial(root + DirSep) && !getWorkspaceRoot(path)) {
                remove workspaceIndex{fileUri};
                treeCache.invalidate(fileUri);
                ++count;
            }
        }
        invalidateIndexCaches();
        log(0, "removed workspace folder %y and the index of %d files", root, count);
    }

    #! Returns the workspace folder that contains the given path, or @ref nothing if it is not in the workspace
    /** If workspace folders are nested, the innermost folder is returned.
    */
    private:internal *string getWorkspaceRoot(string path) {
        *string ret;
        foreach string root in (workspaceRoots) {
            if (path.equalPartial(root + DirSep) && (!ret || root.size() > ret.size())) {
                ret = root;
            }
        }
        return ret;
    }

    #! Applies the initialization options sent by the client
    /** Supported options:
        - @c excludeDirs: list of shell-style glob patterns for directory names that are not searched for source
          files; replaces @ref QLS::Files::DefaultExcludeDirs
        - @c maxIndexFileSize: files larger than this many bytes are not indexed; 0 means no limit
        - @c treeCacheSize: syntax trees of indexed files are cached up to this many bytes of source; 0 disables
          the cache
        - @c diagnostics: \c "qore" (the default) to check standalone scripts with the Qore parser, or
          \c "syntax" to only report syntax errors
        - @c qoreExecutable: the Qore executable used to check scripts; the interpreter running the server by
          default

        Options with invalid values are logged and ignored.
    */
    private:internal applyInitializationOptions(auto opts) {
        if (!exists opts) {
            return;
        }
        if (opts.typeCode() != NT_HASH) {
            log(0, "WARNING: ignoring initializationOptions with invalid type: %s", opts.type());
            return;
        }
        if (exists opts.excludeDirs) {
            if (opts.excludeDirs.typeCode() == NT_LIST
                    && !(select opts.excludeDirs, $1.typeCode() != NT_STRING || !$1)) {
                scanOptions.excludeDirs = cast<list<string>>(opts.excludeDirs);
            } else {
                log(0, "WARNING: ignoring invalid initializationOptions.excludeDirs: %y", opts.excludeDirs);
            }
        }
        if (exists opts.maxIndexFileSize) {
            if (opts.maxIndexFileSize.typeCode() == NT_INT && opts.maxIndexFileSize >= 0) {
                scanOptions.maxFileSize = opts.maxIndexFileSize;
            } else {
                log(0, "WARNING: ignoring invalid initializationOptions.maxIndexFileSize: %y",
                    opts.maxIndexFileSize);
            }
        }
        if (exists opts.diagnostics) {
            if (opts.diagnostics == "qore" || opts.diagnostics == "syntax") {
                diagnosticsMode = opts.diagnostics;
            } else {
                log(0, "WARNING: ignoring invalid initializationOptions.diagnostics: %y", opts.diagnostics);
            }
        }
        if (exists opts.qoreExecutable) {
            if (opts.qoreExecutable.typeCode() == NT_STRING && opts.qoreExecutable) {
                qoreExecutable = opts.qoreExecutable;
            } else {
                log(0, "WARNING: ignoring invalid initializationOptions.qoreExecutable: %y", opts.qoreExecutable);
            }
        }
        if (exists opts.treeCacheSize) {
            if (opts.treeCacheSize.typeCode() == NT_INT && opts.treeCacheSize >= 0) {
                treeCache.setMaxSize(opts.treeCacheSize);
            } else {
                log(0, "WARNING: ignoring invalid initializationOptions.treeCacheSize: %y", opts.treeCacheSize);
            }
        }
        log(0, "file scan options: %y; tree cache size: %d", scanOptions, treeCache.getMaxSize());
    }

    #! Returns the symbol index of a file, or @ref nothing if the file cannot be parsed
    private:internal *FileIndex indexFile(string uri) {
        try {
            return FileIndex::fromFile(uri);
        } catch (hash<ExceptionInfo> ex) {
            log(0, "WARNING: cannot index %s: %s", uri, get_exception_string(ex));
        }
        return NOTHING;
    }

    private:internal parseStdModules() {
        {
            AutoLock al(stdModuleIndexCacheMutex);
            if (exists stdModuleIndexCache.files) {
                stdModuleUris = stdModuleIndexCache.files;
                if (exists stdModuleIndexCache.index) {
                    setStdModuleIndex(stdModuleIndexCache.index);
                }
                return;
            }
        }

        # find standard Qore modules
        list<string> moduleFiles;
        try {
            moduleFiles = Files::find_std_modules(scanOptions);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DIR-READ-FAILURE") {
                log(0, "WARNING: std module scanning failed - %s: %s", ex.err, ex.desc);
                push messagesToSend, Notification::showMessage(
                    jsonRpcVer,
                    MessageType.Warning,
                    "An error happened during reading of standard Qore module files, therefore Qore IntelliSense "
                        "features might not work fully.");
                return;
            }
            rethrow;
        }

        # create a list of file URIs; indexing is deferred until a request needs standard module symbols
        stdModuleUris = map Document::getFileUri($1), moduleFiles;
        log(0, "standard module discovery found %d files", stdModuleUris.size());

        bool keep = QLSServer::keepsIndexes();
        {
            AutoLock al(stdModuleIndexCacheMutex);
            if (!exists stdModuleIndexCache.files) {
                if (keep) {
                    stdModuleIndexCache.files = stdModuleUris;
                }
            } else {
                stdModuleUris = stdModuleIndexCache.files;
            }
            if (exists stdModuleIndexCache.index) {
                setStdModuleIndex(stdModuleIndexCache.index);
            }
        }
    }

    #! Sets the loaded standard module index
    private:internal setStdModuleIndex(hash<string, FileIndex> index) {
        stdModuleIndex = index;
        stdModuleIndexLoaded = True;
        invalidateIndexCaches();
    }

    private:internal ensureStdModuleIndex(string reason = "unspecified") {
        if (stdModuleIndexLoaded) {
            return;
        }

        {
            AutoLock al(stdModuleIndexCacheMutex);
            if (exists stdModuleIndexCache.index) {
                setStdModuleIndex(stdModuleIndexCache.index);
                if (!stdModuleUris.size() && exists stdModuleIndexCache.files) {
                    stdModuleUris = stdModuleIndexCache.files;
                }
                return;
            }
            if (!stdModuleUris.size() && exists stdModuleIndexCache.files) {
                stdModuleUris = stdModuleIndexCache.files;
            }
        }

        if (!stdModuleUris.size()) {
            parseStdModules();
            if (stdModuleIndexLoaded) {
                return;
            }
        }

        # complete the index; files indexed in the background or before a cancellation are kept
        date start = now_us();
        log(0, "indexing standard module files for %s", reason);
        foreach string uri in (stdModuleUris) {
            if (stdIndexPartial{uri}) {
                continue;
            }
            checkCancelled();
            *FileIndex fileIndex = indexFile(uri);
            if (fileIndex) {
                stdIndexPartial{uri} = fileIndex;
            }
        }
        # the files queued for background indexing are done
        pendingStdFiles = ();
        publishStdModuleIndex();

        date end = now_us();
        log(0, "indexing of %d standard module files for %s took: %y", stdModuleIndex.size(), reason, end - start);
    }

    #! Find the metadata directory containing qpp .meta.json files
    private static *string findMetadataDir() {
        # check env override first (for development/testing)
        *string env_dir = ENV.QORE_METADATA_DIR;
        if (env_dir && is_dir(env_dir)) {
            return env_dir;
        }
        # derive from module path: UserModuleDir is <datadir>/qore-modules/
        # strip trailing slash(es) before dirname() to get correct parent
        hash<auto> info = get_qore_library_info();
        string datadir = dirname(regex_subst(info.UserModuleDir, "/+$", ""));
        string metadir = datadir + "/qore/metadata";
        if (is_dir(metadir)) {
            return metadir;
        }
        return NOTHING;
    }

    #! Apply a built metadata cache entry to this server instance
    private:internal applyBuiltinMetadataCache(hash<auto> entry) {
        builtinMetadata = entry.builtinMetadata;
        metaByName = entry.metaByName;
        metaByQualifiedName = entry.metaByQualifiedName;
        metaClassByName = entry.metaClassByName;
        metaPrefixIndex = entry.metaPrefixIndex;
        builtinResolver = entry.builtinResolver;
    }

    #! Sync builtin metadata from the process-wide cache if a background load has completed
    private:internal syncBuiltinMetadata() {
        if (builtinMetadata || !exists pendingMetadataCacheKey) {
            return;
        }
        AutoLock al(builtinMetadataCacheMutex);
        if (builtinMetadataCache.builtinMetadata && builtinMetadataCache.dir == pendingMetadataCacheKey) {
            applyBuiltinMetadataCache(builtinMetadataCache);
            delete pendingMetadataCacheKey;
        }
    }

    #! Stops only the background build, between stages and between names
    /** The worker owns its unfinished indexes. Unwind to the worker before any of them reach the shared cache. */
    private:internal checkMetadataShutdown() {
        if (asyncMetadataLoading && (shutdown || !running)) {
            throw "QLS-METADATA-STOP", "the server is shutting down";
        }
    }

    #! Build immutable builtin metadata and lookup indexes into a standalone cache entry
    private:internal *hash<auto> buildBuiltinMetadataEntry(*string metadir, string cacheKey) {
        checkMetadataShutdown();
        # step 1: extract runtime structure via reflection
        hash<QoreApiMetadata::NamespaceInfo> runtimeMeta;
        try {
            runtimeMeta = QoreApiMetadata::ReflectionMetadataExtractor::extractFromRuntime();
        } catch (hash<ExceptionInfo> ex) {
            return NOTHING;
        }

        checkMetadataShutdown();
        *code checkpoint = asyncMetadataLoading ? \checkMetadataShutdown() : NOTHING;
        # step 2: load qpp doc index (if available)
        *hash<string, hash<auto>> docIndex;
        if (metadir) {
            try {
                docIndex = QoreApiMetadata::QppDocIndex::buildFromDirectory(metadir, checkpoint);
            } catch (hash<ExceptionInfo> ex) {
                # continue with runtime metadata only
            }
        }

        checkMetadataShutdown();
        # step 3: merge
        hash<QoreApiMetadata::NamespaceInfo> merged;
        try {
            merged = QoreApiMetadata::SymbolMerger::merge(runtimeMeta, NOTHING, docIndex, checkpoint);
        } catch (hash<ExceptionInfo> ex) {
            return NOTHING;
        }

        checkMetadataShutdown();
        # step 4: build fast lookup indexes in local hashes
        hash<string, list<hash<auto>>> localByName = {};
        hash<string, hash<auto>> localByQualified = {};
        hash<string, hash<auto>> localClassByName = {};
        hash<string, list<string>> localPrefixIndex = {};
        buildMetadataIndexInto(merged, \localByName, \localByQualified, \localClassByName,
            \localPrefixIndex);

        checkMetadataShutdown();
        # step 5: the resolver for expressions, with the pseudo-classes of the basic types, which are only in the
        # qpp metadata
        list<hash<QoreApiMetadata::ClassInfo>> pseudoClasses = docIndex
            ? QoreApiMetadata::SymbolMerger::extractPseudoClasses(docIndex)
            : ();
        BuiltinResolver resolver(localByName, localClassByName, pseudoClasses, merged);

        return {
            "dir": cacheKey,
            "builtinMetadata": merged,
            "metaByName": localByName,
            "metaByQualifiedName": localByQualified,
            "metaClassByName": localClassByName,
            "metaPrefixIndex": localPrefixIndex,
            "builtinResolver": resolver,
            "docCount": docIndex ? docIndex.size() : 0,
            "pseudoClassCount": pseudoClasses.size(),
        };
    }

    #! Background worker for asynchronous builtin metadata loading
    private loadBuiltinMetadataBackground(*string metadir, string cacheKey) {
        on_exit {
            metadataLoadingCounter.dec();
        }
        try {
            *hash<auto> entry = buildBuiltinMetadataEntry(metadir, cacheKey);
            checkMetadataShutdown();
            if (!entry) {
                log(0, "WARNING: background builtin metadata loading produced no metadata");
                return;
            }
            {
                AutoLock al(builtinMetadataCacheMutex);
                if (!builtinMetadataCache.builtinMetadata || builtinMetadataCache.dir != cacheKey) {
                    builtinMetadataCache = entry;
                }
            }
            log(0, "background metadata index built: %d names, %d qualified, %d classes (%d qpp entries, %d "
                "pseudo-classes)", entry.metaByName.size(), entry.metaByQualifiedName.size(),
                entry.metaClassByName.size(), entry.docCount, entry.pseudoClassCount);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "QLS-METADATA-STOP") {
                return;
            }
            log(0, "WARNING: background builtin metadata loading failed - %s: %s", ex.err, ex.desc);
        }
    }

    #! Load builtin metadata from qpp .meta.json files + reflection
    private:internal loadBuiltinMetadata() {
        *string metadir = findMetadataDir();
        string cacheKey = metadir ?? "";

        {
            AutoLock al(builtinMetadataCacheMutex);
            if (builtinMetadataCache.builtinMetadata && builtinMetadataCache.dir == cacheKey) {
                applyBuiltinMetadataCache(builtinMetadataCache);
                log(0, "metadata index reused: %d names, %d qualified, %d classes",
                    metaByName.size(), metaByQualifiedName.size(), metaClassByName.size());
                return;
            }
        }

        bool keep = QLSServer::keepsIndexes();
        # a background load gives its result to this server through the process-wide cache
        if (asyncMetadataLoading && keep) {
            pendingMetadataCacheKey = cacheKey;
            metadataLoadingCounter.inc();
            on_error {
                metadataLoadingCounter.dec();
                remove pendingMetadataCacheKey;
            }
            background loadBuiltinMetadataBackground(metadir, cacheKey);
            return;
        }

        *hash<auto> entry = buildBuiltinMetadataEntry(metadir, cacheKey);
        if (!entry) {
            log(0, "WARNING: builtin metadata loading produced no metadata");
            return;
        }

        applyBuiltinMetadataCache(entry);
        if (metadir) {
            log(0, "loaded %d qpp metadata entries from %s", entry.docCount, metadir);
        }
        log(0, "metadata index built: %d names, %d qualified, %d classes",
            metaByName.size(), metaByQualifiedName.size(), metaClassByName.size());
        log(0, "builtin resolver created: %d pseudo-classes", entry.pseudoClassCount);

        if (keep) {
            AutoLock al(builtinMetadataCacheMutex);
            if (!builtinMetadataCache.builtinMetadata || builtinMetadataCache.dir != cacheKey) {
                builtinMetadataCache = entry;
            }
        }
    }

    #! Build fast lookup indexes from the metadata tree into target hashes
    private:internal buildMetadataIndexInto(hash<auto> ns,
            reference<hash<string, list<hash<auto>>>> byName,
            reference<hash<string, hash<auto>>> byQualified,
            reference<hash<string, hash<auto>>> classByName,
            reference<hash<string, list<string>>> prefixIndex) {
        # index classes
        foreach hash<auto> c in (ns.classes) {
            indexMetadataEntryInto(c.name, c.full_name, c + {"symbol_type": "class"},
                \byName, \byQualified, \prefixIndex);
            classByName{c.name} = c;
            # also index by unqualified full_name parts
            if (c.full_name != c.name) {
                classByName{c.full_name} = c;
            }
            # index methods
            foreach hash<auto> m in (c.instance_methods) {
                indexMetadataEntryInto(m.name, m.full_name,
                    m + {"symbol_type": "method", "class_name": c.name}, \byName, \byQualified, \prefixIndex);
            }
            foreach hash<auto> m in (c.static_methods) {
                indexMetadataEntryInto(m.name, m.full_name,
                    m + {"symbol_type": "static_method", "class_name": c.name}, \byName, \byQualified, \prefixIndex);
            }
        }

        # index functions
        foreach hash<auto> f in (ns.functions) {
            indexMetadataEntryInto(f.name, f.full_name, f + {"symbol_type": "function"},
                \byName, \byQualified, \prefixIndex);
        }

        # index constants
        foreach hash<auto> c in (ns.constants) {
            indexMetadataEntryInto(c.name, c.full_name, c + {"symbol_type": "constant"},
                \byName, \byQualified, \prefixIndex);
        }

        # index hashdecls
        foreach hash<auto> h in (ns.hashdecls) {
            indexMetadataEntryInto(h.name, h.full_name, h + {"symbol_type": "hashdecl"},
                \byName, \byQualified, \prefixIndex);
        }

        # index enums
        foreach hash<auto> e in (ns.enums) {
            indexMetadataEntryInto(e.name, e.full_name, e + {"symbol_type": "enum"},
                \byName, \byQualified, \prefixIndex);
        }

        # recurse into child namespaces
        foreach hash<auto> child in (ns.namespaces) {
            buildMetadataIndexInto(child, \byName, \byQualified, \classByName, \prefixIndex);
        }
    }

    #! Add an entry to the target metadata indexes
    private:internal indexMetadataEntryInto(string name, string fullName, hash<auto> entry,
            reference<hash<string, list<hash<auto>>>> byName,
            reference<hash<string, hash<auto>>> byQualified,
            reference<hash<string, list<string>>> prefixIndex) {
        checkMetadataShutdown();
        if (!byName{name}) {
            byName{name} = ();
            # add to prefix index on first occurrence of this name
            string key = name[0].lwr();
            if (!prefixIndex{key}) {
                prefixIndex{key} = ();
            }
            prefixIndex{key} += name;
        }
        byName{name} += entry;
        if (!byQualified{fullName}) {
            byQualified{fullName} = entry;
        }
    }


    #=================
    # General methods
    #=================

    #! "initialize" method handler
    private *string meth_initialize(hash<auto> request) {
        log(0, "initialize request received: %Y", request);
        jsonRpcVer = request.jsonrpc;

        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        if (request.params.typeCode() != NT_HASH) {
            return ErrorResponse::invalidRequest(
                request,
                sprintf(
                    "required attribute 'params' has invalid type: %s",
                    request.params.type()
                )
            );
        }
        *string validation = ParamValidator::initializeParams(request, request.params);
        if (validation) {
            return validation;
        }

        # parse/save initialization params
        parentProcessId = request.params.processId;
        clientCapabilities = request.params.capabilities;
        pullDiagnostics = clientCapabilities.textDocument.diagnostic && clientCapabilities.workspace.diagnostics
            .refreshSupport;
        resolveWorkspaceSymbolRanges = (clientCapabilities.workspace.symbol.resolveSupport.properties ?? ())
            .contains("location.range");
        clientName = request.params.clientInfo.name;
        # all workspace folders are indexed; the deprecated rootUri and rootPath parameters are only used when the
        # client does not send workspace folders
        if (request.params.workspaceFolders.typeCode() == NT_LIST && request.params.workspaceFolders) {
            foreach auto folder in (request.params.workspaceFolders) {
                if (folder.typeCode() == NT_HASH && folder.uri.typeCode() == NT_STRING) {
                    addWorkspaceRoot(folder.uri);
                } else {
                    log(0, "WARNING: ignoring invalid workspace folder: %y", folder);
                }
            }
        } else if (request.params.rootUri) {
            addWorkspaceRoot(request.params.rootUri);
        } else if (request.params.rootPath) {
            addWorkspaceRoot(Document::getFileUri(request.params.rootPath));
        }
        applyInitializationOptions(request.params.initializationOptions);

        try {
            # index all Qore files in the current workspace
            parseFilesInWorkspace();
        } catch (hash<ExceptionInfo> ex) {
            return ErrorResponse::invalidParams(request, sprintf("%s: %s: %Y", ex.err, ex.desc, ex));
        }

        try {
            # discover standard Qore modules; source parsing is deferred until needed
            parseStdModules();
        } catch (hash<ExceptionInfo> ex) {
            return ErrorResponse::requestInternalError(request, sprintf("%s: %s: %Y", ex.err, ex.desc, ex));
        }

        try {
            # load builtin metadata from qpp .meta.json + reflection
            loadBuiltinMetadata();
        } catch (hash<ExceptionInfo> ex) {
            log(0, "WARNING: builtin metadata loading failed - %s: %s", ex.err, ex.desc);
        }

        # create response
        hash<auto> result = {
            # pull diagnostics are only offered to clients that can be asked to pull them again
            "capabilities": ServerCapabilities + (pullDiagnostics ? {"diagnosticProvider": {
                "identifier": "qore",
                "interFileDependencies": False,
                "workspaceDiagnostics": True,
            }} : {}),
        };

        log(0, "initialization complete!");

        initialized = True;
        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "initialized" notification method handler
    private *string meth_initialized(hash<auto> request) {
        clientInitialized = True;
        log(0, "client initialized!");
        startIndexingProgress();
        return NOTHING;
    }

    #! "shutdown" method handler
    private *string meth_shutdown(hash<auto> request) {
        shutdown = True;
        log(0, "shutdown request received");
        return make_jsonrpc_response(jsonRpcVer, request.id, {});
    }

    #! "exit" notification method handler
    private *string meth_exit(hash<auto> request) {
        log(0, "exit request received");
        if (!shutdown) {
            exitCode = 1;
        }
        log(0, "exitCode: %d", exitCode);
        running = False;
        return NOTHING;
    }

    #! "$/cancelRequest" notification method handler
    private *string meth_cancelRequest(hash<auto> request) {
        # main() cancels requests when the notification is read, so that requests being processed can be
        # cancelled; this handles applications that read messages themselves
        if (exists request.params.id) {
            cancelRequest(request.params.id);
        }
        return NOTHING;
    }


    #===================
    # Workspace methods
    #===================

    #! "workspace/didChangeConfiguration" notification method handler
    private *string meth_ws_didChangeConfiguration(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::didChangeConfigParams(request, request.params);
        if (validation) {
            return validation;
        }

        clientConfig = request.params.settings;
        log(0, "changed configuration received: %Y", clientConfig);

        logging = clientConfig.qore.logging ?? False;
        appendToLog = clientConfig.qore.appendToLog ?? True;
        logVerbosity = clientConfig.qore.logVerbosity ?? 0;
        logVerbosity = (logVerbosity < LOGLEVEL_MIN)
            ? LOGLEVEL_MIN
            : ((logVerbosity > LOGLEVEL_MAX) ? LOGLEVEL_MAX : logVerbosity);

        if ((clientConfig.qore.logFile != NOTHING) &&
            (clientConfig.qore.logFile.typeCode() == NT_STRING)) {
            logFile = clientConfig.qore.logFile;
        } else {
            logFile = getDefaultLogFilePath();
        }
        # close the current log file; it is opened again if logging is enabled
        delete logFh;
        prepareLogFile(logFile);

        if (logging && !logFh) {
            return Notification::showMessage(jsonRpcVer, MessageType.Warning,
                "QLS log file could not be opened. Logging will be turned off.");
        }
        return NOTHING;
    }

    #! "workspace/didChangeWatchedFiles" notification method handler
    /** The URI of an event can be a file or a folder: a client that watches folders reports a deleted or created
        folder with one event for the folder, not one for each file in it, so a deleted folder removes the index of
        the files under it, and a created folder indexes the files under it.
    */
    private *string meth_ws_didChangeWatchedFiles(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::didChangeWatchedFilesParams(request, request.params);
        if (validation) {
            return validation;
        }

        # handle changes
        list<auto> changes = request.params.changes;
        foreach hash<auto> change in (changes) {
            string uri = change.uri;
            treeCache.invalidate(uri);
            switch (change.type) {
                case FileChangeType.Created:
                case FileChangeType.Changed:
                    # open documents are kept up to date by the editor
                    if (documents{uri}) {
                        break;
                    }
                    if (indexWorkspaceFolder(uri)) {
                        break;
                    }
                    if (!isIndexedWorkspaceFile(uri)) {
                        remove workspaceIndex{uri};
                        invalidateIndexCaches();
                        break;
                    }
                    *FileIndex index = indexFile(uri);
                    if (index) {
                        workspaceIndex{uri} = index;
                    } else {
                        remove workspaceIndex{uri};
                    }
                    invalidateIndexCaches();
                    break;
                case FileChangeType.Deleted:
                    remove workspaceIndex{uri};
                    # a deleted folder: the files under it
                    removeWorkspaceFilesUnder(uri);
                    invalidateIndexCaches();
                    break;
                default:
                    break;
            }
        }
        # the workspace diagnostics include the syntax errors of the changed files
        if (changes) {
            refreshWorkspaceDiagnostics();
        }
        return NOTHING;
    }

    #! Removes the index of the workspace files under a folder
    /** The index of documents open in the editor, which the editor keeps up to date, is removed like that of other
        files, but the documents stay open.

        @param uri the URI of a deleted folder (or file, which has no files under it)

        @return the number of files whose index was removed
    */
    private:internal int removeWorkspaceFilesUnder(string uri) {
        if (uri !~ /^file:\//) {
            return 0;
        }
        # paths are compared, as the URIs of the client can be encoded differently; "/ws/sub2/x.q" is not under
        # "/ws/sub"
        string prefix = regex_subst(Document::getFilePath(uri), "(.)/+$", "$1") + DirSep;
        int count = 0;
        foreach string fileUri in (keys workspaceIndex) {
            if (Document::getFilePath(fileUri).equalPartial(prefix)) {
                remove workspaceIndex{fileUri};
                treeCache.invalidate(fileUri);
                ++count;
            }
        }
        if (count) {
            log(1, "removed the index of %d files under deleted folder %y", count, uri);
        }
        return count;
    }

    #! Indexes the workspace files under a created or changed folder
    /** Files that are open in the editor, excluded or not in a workspace folder are not indexed.

        @param uri the URI of a created or changed file or folder

        @return @ref True if the URI is a folder, @ref False if it is not (a file, or a path that does not exist)
    */
    private:internal bool indexWorkspaceFolder(string uri) {
        if (uri !~ /^file:\//) {
            return False;
        }
        string path = regex_subst(Document::getFilePath(uri), "(.)/+$", "$1");
        if (!is_dir(path)) {
            return False;
        }
        list<string> files;
        try {
            files = Files::find_qore_files(path, scanOptions);
        } catch (hash<ExceptionInfo> ex) {
            log(0, "WARNING: cannot read folder %y: %s", path, get_exception_string(ex));
            return True;
        }
        int count = 0;
        foreach string file in (files) {
            string fileUri = Document::getFileUri(file);
            treeCache.invalidate(fileUri);
            if (documents{fileUri} || !isIndexedWorkspaceFile(fileUri)) {
                continue;
            }
            *FileIndex index = indexFile(fileUri);
            if (index) {
                workspaceIndex{fileUri} = index;
                ++count;
            } else {
                remove workspaceIndex{fileUri};
            }
        }
        invalidateIndexCaches();
        log(1, "indexed %d files under folder %y", count, uri);
        return True;
    }

    #! "workspace/willRenameFiles" method handler
    /** Returns the edits to the directives of open documents and workspace files that refer to the renamed files
        by path, and to the relative paths of moved files.
    */
    private *string meth_ws_willRenameFiles(hash<auto> request) {
        if (request.params.files.typeCode() != NT_LIST) {
            return ErrorResponse::invalidParams(request, "required attribute 'files' is missing");
        }
        hash<string, list<hash<auto>>> changes = {};
        foreach auto file in (request.params.files) {
            if (file.typeCode() != NT_HASH || file.oldUri !~ /^file:\// || file.newUri !~ /^file:\//) {
                continue;
            }
            string oldPath = Document::getFilePath(file.oldUri);
            string newPath = Document::getFilePath(file.newUri);
            # the name without the extension, which module paths can omit
            string name = regex_subst(basename(oldPath), "\\.[^.]*$", "");
            foreach hash<auto> candidate in (getRenameCandidates(name, oldPath)) {
                list<hash<auto>> edits = DocumentLinks::getRenameEdits(Document::getFilePath(candidate.uri),
                    candidate.text, oldPath, newPath);
                if (edits) {
                    changes{candidate.uri} = (changes{candidate.uri} ?? ()) + edits;
                }
            }
        }
        return make_jsonrpc_response(jsonRpcVer, request.id, changes ? {"changes": changes} : NOTHING);
    }

    #! Returns the open documents and indexed workspace files that can refer to a renamed file
    /** @param name the file name without its extension
        @param oldPath the path of the renamed file, which is always a candidate

        @return a list of hashes with \c uri and \c text keys; open documents have their editor text
    */
    private:internal list<hash<auto>> getRenameCandidates(string name, string oldPath) {
        list<hash<auto>> ret = ();
        foreach hash<auto> i in (documents.pairIterator()) {
            *string text = i.value.getText();
            if (text && i.key =~ /^file:\// && (text.find(name) != -1 || Document::getFilePath(i.key) == oldPath)) {
                push ret, {"uri": i.key, "text": text};
            }
        }
        foreach FileIndex index in (workspaceIndex.iterator()) {
            string uri = index.getUri();
            if (index.sourceContains(name) || Document::getFilePath(uri) == oldPath) {
                try {
                    # a file in another encoding is read as before, without a check of its encoding
                    push ret, {"uri": uri, "text": ReadOnlyFile::readTextFile(Document::getFilePath(uri), NOTHING, -1,
                        ENCODING_ERRORS_KEEP)};
                } catch (hash<ExceptionInfo> ex) {
                    log(1, "cannot read %s for renaming: %s: %s", uri, ex.err, ex.desc);
                }
            }
        }
        return ret;
    }

    #! "workspace/didChangeWorkspaceFolders" notification method handler
    /** Indexes added workspace folders and removes the index of the files in removed workspace folders.
    */
    private *string meth_ws_didChangeWorkspaceFolders(hash<auto> request) {
        *hash<auto> event = request.params.event;
        if (event.typeCode() != NT_HASH) {
            log(0, "WARNING: 'workspace/didChangeWorkspaceFolders' notification without a valid event: %y",
                request.params);
            return NOTHING;
        }
        foreach auto folder in (event.removed) {
            if (folder.typeCode() == NT_HASH && folder.uri.typeCode() == NT_STRING) {
                removeWorkspaceRoot(folder.uri);
            }
        }
        foreach auto folder in (event.added) {
            if (folder.typeCode() == NT_HASH && folder.uri.typeCode() == NT_STRING) {
                *string root = addWorkspaceRoot(folder.uri);
                if (root) {
                    indexWorkspaceRoot(root);
                }
                startIndexingProgress();
            }
        }
        return NOTHING;
    }

    #! Returns @ref True if the given file is in the workspace and is indexed according to the scan options
    private:internal bool isIndexedWorkspaceFile(string uri) {
        if (uri !~ /^file:\//) {
            return False;
        }
        string path = Document::getFilePath(uri);
        *string root = getWorkspaceRoot(path);
        if (!root || !Files::is_valid_qore_file(path)) {
            return False;
        }
        return !Files::is_excluded_path(path, root, scanOptions);
    }

    #! "workspace/symbol" method handler
    private *string meth_ws_symbol(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::workspaceSymbolParams(request, request.params);
        if (validation) {
            return validation;
        }

        # get the search query
        string query = request.params.query;
        log(1, "workspace symbols requested; query: '%s'", query);

        # find matching symbols
        list<auto> symbols = findWorkspaceSymbols(query, False);
        log(1, "found %d workspace symbols for query: '%s'", symbols.size(), query);

        if (resolveWorkspaceSymbolRanges) {
            # the ranges are resolved when a symbol is selected; the data identifies the symbol in its file: its
            # qualified name, kind and the number of symbols before it in the file with the same name and kind
            hash<string, int> counts = {};
            symbols = map QLSServer::makeUnresolvedWorkspaceSymbol($1, \counts), symbols;
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, symbols);
    }

    #! Returns a workspace symbol whose location has no range, for workspaceSymbol/resolve
    /** @param symbol the symbol with its location
        @param counts the number of symbols with the same file, name and kind already returned, which is updated
    */
    private:internal static hash<auto> makeUnresolvedWorkspaceSymbol(hash<auto> symbol,
            reference<hash<string, int>> counts) {
        string key = sprintf("%s:%s:%d", symbol.location.uri, symbol.name, symbol.kind);
        int index = counts{key} ?? 0;
        counts{key} = index + 1;
        return {
            "name": symbol.name,
            "kind": symbol.kind,
            "location": {"uri": symbol.location.uri},
            "data": {"index": index},
        };
    }

    #! "workspaceSymbol/resolve" method handler
    /** Adds the range to the location of a workspace symbol returned without it by workspace/symbol; the symbol is
        returned without a range if its file no longer has it.
    */
    private *string meth_wsSymbol_resolve(hash<auto> request) {
        if (!request.hasKey("params") || request.params.typeCode() != NT_HASH) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::workspaceSymbolResolveParams(request, request.params);
        if (validation) {
            return validation;
        }
        hash<auto> symbol = request.params;
        string uri = symbol.location.uri;
        *FileIndex index = documents{uri} ? documents{uri}.getIndex() : workspaceIndex{uri};
        if (index) {
            list<auto> matches = select index.findMatchingSymbols(symbol.name, True), $1.kind == symbol.kind;
            int i = symbol.data.index.typeCode() == NT_INT ? symbol.data.index : 0;
            *hash<auto> match = matches[i] ?? matches[0];
            if (match) {
                symbol.location = match.location;
            }
        }
        return make_jsonrpc_response(jsonRpcVer, request.id, symbol);
    }

    #! "workspace/diagnostic" method handler
    /** Returns the diagnostics of the open documents and of the indexed workspace files: the current diagnostics of
        open documents, including those of Qore checks, and the syntax errors found when the other files were
        indexed; the Qore parser checks scripts when they are saved, not when they are indexed.

        Files without diagnostics are only reported if the client has a result for them, so their diagnostics
        are removed; files whose diagnostics have not changed are reported as unchanged.
    */
    private *string meth_ws_diagnostic(hash<auto> request) {
        if (!request.hasKey("params") || request.params.typeCode() != NT_HASH) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::workspaceDiagnosticParams(request, request.params);
        if (validation) {
            return validation;
        }
        hash<string, string> previous = map {$1.uri: $1.value}, request.params.previousResultIds ?? ();

        list<hash<auto>> reports = ();
        hash<string, bool> seenUris = {};
        foreach hash<auto> i in (documents.pairIterator()) {
            if (!ignoredUris{i.key}) {
                seenUris{i.key} = True;
                list<auto> diags = getCurrentDiagnostics(i.value);
                *string prevId = remove previous{i.key};
                bool hadReported = reportedWorkspaceDiagnostics{i.key} ?? False;
                *hash<auto> report = QLSServer::makeWorkspaceDiagnosticReport(i.key, i.value.getVersion(),
                    diags, prevId, hadReported);
                if (report) {
                    reports += report;
                }
                if (diags) {
                    reportedWorkspaceDiagnostics{i.key} = True;
                } else {
                    remove reportedWorkspaceDiagnostics{i.key};
                }
            }
        }
        foreach hash<auto> i in (workspaceIndex.pairIterator()) {
            if (!documents{i.key} && !ignoredUris{i.key}) {
                seenUris{i.key} = True;
                list<auto> diags = i.value.getDiagnostics();
                *string prevId = remove previous{i.key};
                bool hadReported = reportedWorkspaceDiagnostics{i.key} ?? False;
                *hash<auto> report = QLSServer::makeWorkspaceDiagnosticReport(i.key, NOTHING,
                    diags, prevId, hadReported);
                if (report) {
                    reports += report;
                }
                if (diags) {
                    reportedWorkspaceDiagnostics{i.key} = True;
                } else {
                    remove reportedWorkspaceDiagnostics{i.key};
                }
            }
        }
        # files that are no longer in the workspace have no diagnostics
        foreach hash<auto> i in (previous.pairIterator()) {
            reports += QLSServer::makeWorkspaceDiagnosticReport(i.key, NOTHING, (), i.value);
            remove reportedWorkspaceDiagnostics{i.key};
        }
        foreach string uri in (keys reportedWorkspaceDiagnostics) {
            if (!seenUris{uri}) {
                reports += QLSServer::makeWorkspaceDiagnosticReport(uri, NOTHING, (), NOTHING, True);
                remove reportedWorkspaceDiagnostics{uri};
            }
        }
        return make_jsonrpc_response(jsonRpcVer, request.id, {"items": reports});
    }

    #! Returns the workspace diagnostic report of a file
    /** @param uri the URI of the file
        @param version the version of an open document, or @ref nothing for a file that is not open
        @param diagnostics the current diagnostics of the file
        @param previousResultId the result ID of the diagnostics of the file that the client has, if any
        @param hadReported @ref True if the server previously reported non-empty diagnostics for this URI (so an
            empty report is sent once to clear stale markers for clients that omit \c previousResultIds)

        @return the report: \c "unchanged" if the diagnostics have the previous result ID, otherwise \c "full"; or
        @ref nothing for a file without diagnostics that the client has no result for
    */
    private:internal static *hash<auto> makeWorkspaceDiagnosticReport(string uri, *int version,
            list<auto> diagnostics, *string previousResultId, bool hadReported = False) {
        if (!diagnostics && !previousResultId && !hadReported) {
            return NOTHING;
        }
        string resultId = SHA1(make_json(diagnostics));
        hash<auto> report = {
            "uri": uri,
            "version": version,
            "resultId": resultId,
        };
        if (resultId == previousResultId) {
            return report + {"kind": "unchanged"};
        }
        return report + {"kind": "full", "items": diagnostics};
    }


    #==================
    # Document methods
    #==================

    #! "textDocument/didOpen" notification method handler
    private softlist<auto> meth_td_didOpen(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            log(1, "'textDocument/didOpen' request missing required attribute 'params'");
            return NOTHING;
        }

        # extract params hashes
        list<auto> paramsList;
        if (request.params.typeCode() == NT_LIST) {
            foreach auto p in (request.params) {
                if (p) {
                    paramsList += p;
                }
            }
        } else if (request.params.typeCode() == NT_HASH) {
            paramsList += request.params;
        } else {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is not an array or object");
        }

        # go through the params hashes
        list<auto> responses;
        foreach hash<auto> params in (paramsList) {
            *string validation = ParamValidator::textDocumentItem(request, params);
            if (validation) {
                log(1, "'textDocument/didOpen' request failed validation: %s", validation);
                continue;
            }

            reference textDoc = \params.textDocument;
            *Document doc;
            # ignore non-local files
            if (textDoc.uri =~ /^file:\//) {
                # the open document replaces the index of the file (matching by exact URI or canonical path for
                # escaped characters / symlinks); the editor text may differ from the file on disk
                string openKey = QLSServer::canonicalUriKey(textDoc.uri);
                list<string> removedUris = ();
                if (remove workspaceIndex{textDoc.uri}) {
                    push removedUris, textDoc.uri;
                }
                foreach string wsUri in (keys workspaceIndex) {
                    if (QLSServer::canonicalUriKey(wsUri) == openKey) {
                        remove workspaceIndex{wsUri};
                        push removedUris, wsUri;
                    }
                }
                if (removedUris) {
                    openShadowedWorkspaceUris{textDoc.uri} = removedUris;
                    invalidateIndexCaches();
                }
                treeCache.invalidate(textDoc.uri);
                doc = new Document(textDoc.uri, textDoc.text, textDoc.languageId, textDoc.version);
            } else {
                ignoredUris{textDoc.uri} = True;
                log(1, "added URI to ignored: '%s'", textDoc.uri);
            }
            if (doc != NOTHING) {
                documents{textDoc.uri} = doc;
                invalidateOpenDocCaches();
                log(1, "opened text document: '%s'", textDoc.uri);
                # the Qore parser checks the file, so the editor text must be the same as the file
                if (QLSServer::sameAsFile(doc)) {
                    checkWithQore(doc);
                }
                # clients that pull diagnostics get no notification
                *string notification = publishDiagnostics(doc);
                if (notification) {
                    responses += notification;
                }
                continue;
            }

            responses += Notification::diagnostics(jsonRpcVer, textDoc.uri);
        }
        return responses;
    }

    #! "textDocument/didChange" notification method handler
    private *string meth_td_didChange(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            log(1, "'textDocument/didChange' request missing required attribute 'params'");
            return NOTHING;
        }
        *string validation = ParamValidator::versionedTextDocumentIdentifier(request, request.params);
        if (validation) {
            log(1, "'textDocument/didChange' request failed validation: %s", validation);
            return NOTHING;
        }

        # handle changes
        hash<auto> textDoc = request.params.textDocument;
        if (ignoredUris{textDoc.uri}) {
            log(2, "'textDocument/didChange' request for ignored URI '%s'", textDoc.uri);
            return NOTHING;
        }
        if (!exists documents{textDoc.uri}) {
            log(1, "'textDocument/didChange' request attempted to change non-existent or not opened "
                "document '%s'", textDoc.uri);
            return NOTHING;
        }

        reference doc = \documents{textDoc.uri};
        foreach hash<auto> change in (request.params.contentChanges) {
            doc.didChange(change);
        }
        doc.changeVersion(textDoc.version);
        invalidateOpenDocCaches();
        log(1, "text document changed: '%s'", textDoc.uri);

        # the diagnostics of the last Qore check are for the saved text, so the syntax errors are published until
        # the document is saved again
        return publishDiagnostics(doc);
    }

    #! "textDocument/willSave" notification method handler
    private *string meth_td_willSave(hash<auto> request) {
        # ignore for now
        return NOTHING;
    }

    #! "textDocument/willSaveWaitUntil" method handler
    private *string meth_td_willSaveWaitUntil(hash<auto> request) {
        return ErrorResponse::invalidRequest(request);
    }

    #! "textDocument/didSave" notification method handler
    private *string meth_td_didSave(hash<auto> request) {
        *string uri = request.params.textDocument.uri;
        if (!uri || ignoredUris{uri} || !documents{uri}) {
            return NOTHING;
        }
        Document doc = documents{uri};
        checkWithQore(doc);
        refreshDiagnostics();
        return publishDiagnostics(doc);
    }

    #! Returns the current diagnostics of an open document
    /** The diagnostics of the last Qore check are returned if the document has not changed since (or has been
        reverted/undone back to the exact checked text), as they include the syntax errors and are more accurate;
        otherwise the syntax errors of the syntax tree are returned.
    */
    private:internal list<auto> getCurrentDiagnostics(Document doc) {
        *hash<auto> checked = qoreDiagnostics{doc.getUri()};
        if (checked && (checked.version == doc.getVersion() || checked.textHash == SHA1(doc.getText()))) {
            return checked.diagnostics;
        }
        return doc.getParseErrorCount() ? doc.getDiagnostics() : ();
    }

    #! Returns the diagnostics notification for an open document, or @ref nothing if the client pulls diagnostics
    private:internal *string publishDiagnostics(Document doc) {
        if (pullDiagnostics) {
            return NOTHING;
        }
        return Notification::diagnostics(jsonRpcVer, doc.getUri(), getCurrentDiagnostics(doc));
    }

    #! Asks a client that pulls diagnostics to pull them again, after a Qore check
    private:internal refreshDiagnostics() {
        if (pullDiagnostics) {
            push messagesToSend, make_json({
                "jsonrpc": jsonRpcVer,
                "id": sprintf("qls-diagnostic-refresh-%d", ++diagnosticRefreshCount),
                "method": "workspace/diagnostic/refresh",
            });
        }
    }

    #! Asks a client that pulls diagnostics to pull them again after the workspace index changes
    /** Workspace diagnostics are pulled when the client is initialized; indexing during initialization does not
        need a refresh.
    */
    private:internal refreshWorkspaceDiagnostics() {
        if (clientInitialized) {
            refreshDiagnostics();
        }
    }

    #! "textDocument/diagnostic" method handler
    /** Returns the current diagnostics of an open document for clients that pull diagnostics.
    */
    private *string meth_td_diagnostic(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }
        string uri = request.params.textDocument.uri;
        return make_jsonrpc_response(jsonRpcVer, request.id, {
            "kind": "full",
            "items": (!ignoredUris{uri} && documents{uri}) ? getCurrentDiagnostics(documents{uri}) : (),
        });
    }

    #! Returns @ref True if the text of an open document is the same as the file
    private:internal static bool sameAsFile(Document doc) {
        try {
            # a file in another encoding is read as before, without a check of its encoding
            return ReadOnlyFile::readTextFile(Document::getFilePath(doc.getUri()), NOTHING, -1, ENCODING_ERRORS_KEEP)
                == doc.getText();
        } catch (hash<ExceptionInfo> ex) {
            # a file that cannot be read cannot be checked
        }
        return False;
    }

    #! Returns @ref True if the file is a standalone script that can be checked with the Qore parser
    /** Files other than standalone scripts, such as modules and classes, are parts of a larger program and would
        report errors for the parts that they do not contain.
    */
    static bool isStandaloneScript(string path) {
        *string ext = (path =~ x/\.([^.\/]+)$/)[0];
        if (ext) {
            return StandaloneScriptExtensions{ext.lwr()} ?? False;
        }
        # scripts without an extension are recognized by their "#!" line
        return Files::is_valid_qore_file(path);
    }

    #! The extensions of standalone Qore scripts
    const StandaloneScriptExtensions = {
        "q": True,
        "qr": True,
        "qtest": True,
    };

    #! Checks a saved document with the Qore parser and stores its diagnostics
    /** Standalone scripts are parsed with <tt>qore --diag-format=json</tt> in a separate process, so the modules
        that the script requires are loaded there and not in the server.  Other documents, and documents whose
        check fails, keep the syntax errors of the syntax tree.
    */
    private:internal checkWithQore(Document doc) {
        string uri = doc.getUri();
        remove qoreDiagnostics{uri};
        if (diagnosticsMode != "qore" || uri !~ /^file:\//) {
            return;
        }
        string path = Document::getFilePath(uri);
        if (!QLSServer::isStandaloneScript(path)) {
            return;
        }
        # the check runs an external program with the module's access: not for code restricted from running external
        # processes, for which the syntax errors of the syntax tree are kept (qore#6943)
        if (SandboxManager::isLentToRestricted(DOM_EXTERNAL_PROCESS)) {
            log(0, "WARNING: not checking %s: the calling code is restricted from the EXTERNAL_PROCESS functional "
                "domain", path);
            return;
        }
        # the Windows command shell expands %name% even in quoted arguments, so such paths cannot be passed safely
        if (PlatformOS == "Windows" && (path.find("%") != -1 || getQoreExecutable().find("%") != -1)) {
            log(0, "WARNING: not checking %s: the path cannot be passed to the command shell", path);
            return;
        }
        string cmd = sprintf("%s --diag-format=json -W %s %s", QLSServer::shellQuote(getQoreExecutable()),
            QLSServer::shellQuote(path), PlatformOS == "Windows" ? "2>NUL" : "2>/dev/null");
        int rc;
        auto parsed;
        try {
            string out = backquote(cmd, \rc);
            parsed = parse_json(trim(out));
        } catch (hash<ExceptionInfo> ex) {
            log(0, "WARNING: checking %s with %y failed (exit code %d): %s: %s", path, getQoreExecutable(), rc,
                ex.err, ex.desc);
            return;
        }
        if (parsed.typeCode() != NT_LIST) {
            log(0, "WARNING: checking %s with %y gave no diagnostics list (exit code %d)", path, getQoreExecutable(),
                rc);
            return;
        }
        list<hash<auto>> diagnostics = ();
        foreach auto d in (parsed) {
            # diagnostics in included files are not shown in this document
            if (d.typeCode() == NT_HASH && d.file == path) {
                push diagnostics, QLSServer::makeQoreDiagnostic(d, doc);
            }
        }
        qoreDiagnostics{uri} = {
            "version": doc.getVersion(),
            "textHash": SHA1(doc.getText()),
            "diagnostics": diagnostics,
        };
        log(1, "Qore check of %s: %d diagnostics", path, diagnostics.size());
    }

    #! Returns the Qore executable used to check scripts
    private:internal string getQoreExecutable() {
        if (!qoreExecutable) {
            # the interpreter running the server has the same version and module path
            qoreExecutable = is_file("/proc/self/exe") ? realpath("/proc/self/exe") : "qore";
        }
        return qoreExecutable;
    }

    #! Returns the argument quoted for the command shell
    static string shellQuote(string arg) {
        if (PlatformOS == "Windows") {
            return "\"" + replace(arg, "\"", "\\\"") + "\"";
        }
        return "'" + replace(arg, "'", "'\\''") + "'";
    }

    #! Returns an LSP diagnostic for a Qore parse diagnostic
    /** @param d a diagnostic in the format of @ref Qore::ParseDiagnosticInfo "ParseDiagnosticInfo": lines are
        1-based, columns are 0-based and the end column is exclusive; a column of -1 is unknown
        @param doc the document, for the length of lines when the end column is unknown

        @return an LSP diagnostic; the fixes of the Qore diagnostic are in its \c data
    */
    static hash<auto> makeQoreDiagnostic(hash<auto> d, Document doc) {
        int startLine = max(d.startLine - 1, 0);
        int endLine = d.endLine > 0 ? d.endLine - 1 : startLine;
        int startChar = d.startColumn >= 0 ? d.startColumn : 0;
        int endChar = d.endColumn >= 0 ? d.endColumn : (doc.getLine(endLine) ?? "").length();
        if (endLine == startLine && endChar < startChar) {
            endChar = startChar;
        }
        hash<auto> diag = {
            "range": {
                "start": {"line": startLine, "character": startChar},
                "end": {"line": endLine, "character": endChar},
            },
            "severity": d.severity == "error" ? DiagnosticSeverity.Error : DiagnosticSeverity.Warning,
            "source": "qore",
            "code": d.id ?? d.code,
            "message": d.hint ? sprintf("%s\n%s", d.message, d.hint) : d.message,
        };
        if (d.fixes) {
            diag.data = {"fixes": d.fixes};
        }
        return diag;
    }

    #! LSP DiagnosticSeverity values
    const DiagnosticSeverity = {
        "Error": 1,
        "Warning": 2,
    };

    #! "textDocument/didClose" notification method handler
    private *string meth_td_didClose(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            log(1, "'textDocument/didClose' request missing required attribute 'params'");
            return NOTHING;
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            log(1, "'textDocument/didClose' request failed validation: %s", validation);
            return NOTHING;
        }

        if (ignoredUris{request.params.textDocument.uri}) {
            log(2, "'textDocument/didClose' request for ignored URI '%s'",
                request.params.textDocument.uri);
            return NOTHING;
        }

        if (!exists documents{request.params.textDocument.uri}) {
            log(1, "'textDocument/didClose' request attempted to close non-existent or not opened "
                "document '%s'", request.params.textDocument.uri);
            return NOTHING;
        }

        string uri = request.params.textDocument.uri;
        Document closedDoc = remove documents{uri};
        *list<string> shadowedUris = remove openShadowedWorkspaceUris{uri};
        string closeKey = QLSServer::canonicalUriKey(uri);
        list<string> matchedStdUris = ();
        if (stdModuleIndex) {
            if (exists stdModuleIndex{uri}) {
                push matchedStdUris, uri;
            }
            foreach string sUri in (keys stdModuleIndex) {
                if (sUri != uri && QLSServer::canonicalUriKey(sUri) == closeKey) {
                    push matchedStdUris, sUri;
                }
            }
        }
        # Restore the on-disk symbols into the owning index(es), discarding any unsaved editor changes;
        # a file belonging only to stdModuleIndex is restored there and not duplicated into workspaceIndex.
        if (shadowedUris || matchedStdUris) {
            foreach string rUri in (shadowedUris) {
                try {
                    workspaceIndex{rUri} = FileIndex::fromFile(rUri);
                } catch (hash<ExceptionInfo> ex) {
                    log(1, "failed to re-index closed workspace document '%s': %s: %s",
                        rUri, ex.err, ex.desc);
                }
            }
            foreach string sUri in (matchedStdUris) {
                try {
                    stdModuleIndex{sUri} = FileIndex::fromFile(sUri);
                } catch (hash<ExceptionInfo> ex) {
                    log(1, "failed to re-index closed standard module document '%s': %s: %s",
                        sUri, ex.err, ex.desc);
                }
            }
        } else {
            *string closedPath;
            try {
                closedPath = Document::getFilePath(uri);
            } catch () {
            }
            if (closedPath && is_file(closedPath)) {
                try {
                    workspaceIndex{uri} = FileIndex::fromFile(uri);
                } catch (hash<ExceptionInfo> ex) {
                    log(1, "failed to re-index closed document '%s': %s: %s",
                        uri, ex.err, ex.desc);
                }
            } else {
                workspaceIndex{uri} = closedDoc.getIndex();
            }
        }
        invalidateIndexCaches();
        remove qoreDiagnostics{uri};
        remove semanticTokensResults{uri};
        log(1, "closed text document: '%s'", uri);
        # the diagnostics of a closed document are removed; clients that pull diagnostics remove them themselves
        return pullDiagnostics ? NOTHING : Notification::diagnostics(jsonRpcVer, uri);
    }

    #! "textDocument/hover" method handler
    private *string meth_td_hover(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        if (ignoredUris{request.params.textDocument.uri}) {
            log(2, "'textDocument/hover' request for ignored URI '%s'",
                request.params.textDocument.uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, {});
        }

        if (!exists documents{request.params.textDocument.uri}) {
            return ErrorResponse::nonExistentDocument(request);
        }

        # get the document
        Document doc = documents{request.params.textDocument.uri};

        # members of builtin types, qualified builtin names and calls of builtin functions are resolved by the
        # types of their receivers instead of by name
        *hash<auto> builtinHover = getBuiltinHover(doc, request.params.position);
        if (builtinHover) {
            return make_jsonrpc_response(jsonRpcVer, request.id, formatHover(builtinHover));
        }

        # members of the classes in the source are resolved by their definitions, as their symbols have qualified
        # names
        *hash<auto> memberHover = getMemberDefinitionHover(doc, request.params.position);
        if (memberHover) {
            return make_jsonrpc_response(jsonRpcVer, request.id, formatHover(memberHover));
        }

        # find requested symbol in the document
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo) {
            return make_jsonrpc_response(jsonRpcVer, request.id, formatHover(doc.hover(request.params.position)));
        }

        # a basic type in a declaration, such as the "float" of "float x", is a keyword and not a symbol; builtin
        # functions such as float() have the same names
        if (TypeUsageKinds{string(symbolInfo.usage)} && PrimitiveTypes{symbolInfo.name}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, formatHover({
                "range": symbolInfo.range,
                "contents": (),
            }));
        }

        # prepare search query
        string query = symbolInfo.name;
        {
            int lastDoubleColon = query.rfind("::");
            if (lastDoubleColon != -1) {
                query = query.substr(lastDoubleColon + 2);
            }
            if (query.equalPartial("*")) {
                query = query.substr(1);
            }
        }
        bool queryCanBeSourceSymbol = query =~ /^[A-Za-z_][A-Za-z0-9_]*$/;

        # find matching symbols in already parsed documents first; standard modules are loaded lazily below
        list<auto> symbols = findWorkspaceSymbols(query, True);

        for (int i = symbols.size() - 1; i >= 0; i--) {
            if (SymbolUsageFastMap{string(symbolInfo.usage)}) {
                if (!SymbolUsageFastMap{string(symbolInfo.usage)}.contains(symbols[i].kind)) {
                    splice symbols, i, 1;
                }
            }
        }
        bool parsedSymbolMatched = !symbols.empty();

        # prepare results
        hash<auto> result = {"range": symbolInfo.range, "contents": ()};
        foreach hash<auto> symbol in (symbols) {
            *hash<auto> description;
            *Document symbolDoc = getAnyDocument(symbol.location.uri);
            if (symbolDoc) {
                description = symbolDoc.hoverInfo(symbol.kind, symbol.location.range.start);
            }

            if (description) {
                result.contents += QLSServer::formatSourceHover(description);
            }
        }

        # metadata fallback for builtins not found in parsed documents
        if (!result.contents.size() && builtinMetadata) {
            *string hover_md = buildMetadataHover(query, symbolInfo);
            if (hover_md) {
                result.contents += hover_md;
            }
        }

        # full standard-module source parsing is expensive, so only use it after metadata/open docs miss
        if (!result.contents.size() && !parsedSymbolMatched && queryCanBeSourceSymbol) {
            list<auto> stdSymbols = findStdModuleSymbols(query, "hover: " + query);

            for (int i = stdSymbols.size() - 1; i >= 0; i--) {
                if (SymbolUsageFastMap{string(symbolInfo.usage)}) {
                    if (!SymbolUsageFastMap{string(symbolInfo.usage)}.contains(stdSymbols[i].kind)) {
                        splice stdSymbols, i, 1;
                    }
                }
            }

            foreach hash<auto> symbol in (stdSymbols) {
                *hash<auto> description;
                *Document symbolDoc = getIndexedDocument(symbol.location.uri);
                if (symbolDoc) {
                    description = symbolDoc.hoverInfo(symbol.kind, symbol.location.range.start);
                }

                if (description) {
                    result.contents += QLSServer::formatSourceHover(description);
                }
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, formatHover(result));
    }

    #! Returns a hover in the content format that the client asked for
    /** The contents of the hovers are Markdown strings; a client that gives the content formats that it supports
        (\c textDocument.hover.contentFormat) gets them in one \c MarkupContent of its preferred format, converted
        to plain text if that is \c "plaintext", and a client that gives none gets them as \c MarkedString values,
        which are Markdown.

        @param hover the hover, whose \c contents are a list of Markdown strings or a string

        @return the hover for the client
    */
    private:internal hash<auto> formatHover(hash<auto> hover) {
        *string kind = QLSServer::getMarkupKind(clientCapabilities.textDocument.hover.contentFormat);
        if (!kind || !hover.hasKey("contents")) {
            return hover;
        }
        string value = (hover.contents.typeCode() == NT_LIST ? hover.contents : (hover.contents,))
            .join("\n\n---\n\n");
        # a new hash, as the values of the hover can have types
        hash<auto> result = {};
        result.contents = QLSServer::makeMarkupContent(value, kind);
        if (hover.hasKey("range")) {
            result.range = hover.range;
        }
        return result;
    }

    #! Returns the markup kind that the client prefers
    /** @param formats the markup kinds that the client supports in the order of its preference, as given in its
        capabilities (for example \c textDocument.hover.contentFormat)

        @return the first of \c "markdown" and \c "plaintext" in the list, or NOTHING if the client gave neither

        @par Example:
        @code{.py}
# "plaintext"
*string kind = QLSServer::getMarkupKind(("plaintext", "markdown"));
        @endcode
    */
    static *string getMarkupKind(auto formats) {
        if (formats.typeCode() != NT_LIST) {
            return NOTHING;
        }
        foreach auto format in (formats) {
            if (format == "markdown" || format == "plaintext") {
                return format;
            }
        }
        return NOTHING;
    }

    #! Returns an LSP \c MarkupContent value
    /** @param markdown the content as Markdown
        @param kind \c "markdown" or \c "plaintext"; the content is converted to plain text for \c "plaintext"

        @return the \c MarkupContent value
    */
    static hash<auto> makeMarkupContent(string markdown, string kind) {
        return {
            "kind": kind,
            "value": kind == "plaintext" ? QLSServer::markdownToPlainText(markdown) : markdown,
        };
    }

    #! Returns documentation for a client that gives its supported formats in a capability
    /** For documentation values that are a \c string or a \c MarkupContent, such as the documentation of completion
        items and of signatures, where a string is plain text.

        @param markdown the documentation as Markdown
        @param formats the markup kinds that the client supports in the order of its preference, as given in its
        capabilities

        @return a \c MarkupContent of the client's preferred format, or the documentation converted to plain text if
        the client gave no supported format
    */
    static auto makeDocumentation(string markdown, auto formats) {
        *string kind = QLSServer::getMarkupKind(formats);
        return kind
            ? QLSServer::makeMarkupContent(markdown, kind)
            : QLSServer::markdownToPlainText(markdown);
    }

    #! Converts the Markdown of hovers and documentation to plain text
    /** Removes the code fences around signatures, the markers of bold text and the backticks around code spans;
        the lines of code blocks are kept as they are.

        @param markdown the Markdown text

        @return the plain text

        @par Example:
        @code{.py}
# "int size()\n\nReturns: the size"
string text = QLSServer::markdownToPlainText("```qore\nint size()\n```\n\n**Returns:** the size");
        @endcode
    */
    static string markdownToPlainText(string markdown) {
        list<string> lines = ();
        bool code = False;
        foreach string line in (markdown.split("\n")) {
            if (line =~ /^\s*```/) {
                code = !code;
                continue;
            }
            if (!code) {
                line = regex_subst(line, "\\*\\*([^*]+)\\*\\*", "$1", RE_Global);
                line = regex_subst(line, "`([^`]+)`", "$1", RE_Global);
            }
            lines += line;
        }
        return lines.join("\n");
    }

    #! Returns the hover of the builtin symbol of an expression at a position
    /** Handles members accessed with "." on values of builtin types, such as the methods of strings and the members
        of typed hashes, qualified builtin names and calls of builtin functions; other names are resolved by the
        source symbols first.

        @param doc the document
        @param position the LSP position

        @return the LSP hover, or NOTHING if the expression at the position is not resolved with builtin types; the
        hover has no contents if the receiver is a builtin type without the member
    */
    private:internal *hash<auto> getBuiltinHover(Document doc, hash<auto> position) {
        if (!builtinResolver) {
            return NOTHING;
        }
        *list<hash<AstExpressionLink>> chain = doc.getExpressionChain(position);
        if (!chain) {
            return NOTHING;
        }
        hash<AstExpressionLink> last = chain.last();
        if (last.kind == "name") {
            # variables, and names that are neither qualified nor called, are resolved by the source symbols first
            if (last.typeName || (!last.call && last.name.find("::") < 0)) {
                return NOTHING;
            }
        } else if (last.kind != "member") {
            return NOTHING;
        }

        BuiltinSourceNameCheck isSourceName = bool sub (string name) {
            return isSourceSymbolName(name);
        };
        if (chain.size() > 1
                && !builtinResolver.resolve(chain[0..chain.size() - 2], isSourceName).type) {
            # the members of other types are resolved by the source symbols
            return NOTHING;
        }

        list<string> contents = ();
        foreach hash<auto> entry in (builtinResolver.resolve(chain, isSourceName).entries) {
            *string md = formatMetadataEntry(entry);
            if (md) {
                contents += md;
            }
        }
        if (!contents && chain.size() == 1) {
            # a name that is not builtin
            return NOTHING;
        }
        return {
            "range": last.range,
            "contents": contents,
        };
    }

    #! Returns the hover of a member accessed with "." from its definitions in the source
    /** @param doc the document
        @param position the LSP position

        @return the LSP hover, or NOTHING if the position is not on a member of a value or the member has no
        definition in the source
    */
    private:internal *hash<auto> getMemberDefinitionHover(Document doc, hash<auto> position) {
        *list<hash<AstExpressionLink>> chain = doc.getExpressionChain(position);
        if (chain.size() < 2 || chain.last().kind != "member") {
            return NOTHING;
        }
        *list<auto> definitions = doc.resolveDefinition(position);
        if (!definitions && (documents.size() > 1 || workspaceIndex || (stdModuleIndexLoaded && stdModuleIndex))) {
            definitions = resolveDefinitionCrossDoc(doc, position);
        }
        list<string> contents = ();
        foreach hash<auto> location in (definitions) {
            *Document definitionDoc = getAnyDocument(location.uri);
            if (!definitionDoc) {
                continue;
            }
            # a member is declared as a method or as a member
            foreach int kind in (ASTSymbolKind.Method, ASTSymbolKind.Field) {
                *hash<auto> description = definitionDoc.hoverInfo(kind, location.range.start);
                if (description) {
                    contents += QLSServer::formatSourceHover(description);
                    break;
                }
            }
        }
        return contents ? {"range": chain.last().range, "contents": contents} : NOTHING;
    }

    #! Kinds of declarations whose names are not resolved as builtin symbols
    const SourceNameKinds = {
        ASTSymbolKind.Function: True,
        ASTSymbolKind.Method: True,
        ASTSymbolKind.Class: True,
        ASTSymbolKind.Constant: True,
        ASTSymbolKind.Namespace: True,
        ASTSymbolKind.Interface: True,
        ASTSymbolKind.Enum: True,
        ASTSymbolKind.TypeAlias: True,
    };

    #! Returns @ref True if a name is declared in the open documents or the workspace
    /** @param name an unqualified name

        @return @ref True if a function, method, class, constant, namespace, hashdecl, enum or typedef has the name,
        so it does not name a builtin symbol
    */
    private:internal bool isSourceSymbolName(string name) {
        foreach hash<auto> symbol in (findWorkspaceSymbols(name, True)) {
            if (SourceNameKinds{symbol.kind}) {
                return True;
            }
        }
        return False;
    }

    #! Build hover Markdown from builtin metadata
    /** @param name unqualified symbol name
        @param symbolInfo symbol info from findSymbolInfo (has usage, name, range)
        @return Markdown string or NOTHING if no metadata found
    */
    private *string buildMetadataHover(string name, hash<auto> symbolInfo) {
        *list<hash<auto>> entries = metaByName{name};
        if (!entries) {
            return NOTHING;
        }

        # filter by symbol kind using usage info
        *list<auto> validKinds = SymbolUsageFastMap{string(symbolInfo.usage)};
        list<hash<auto>> filtered = ();
        foreach hash<auto> entry in (entries) {
            if (validKinds) {
                int kind = metaSymbolTypeToKind(entry.symbol_type);
                if (kind && !validKinds.contains(kind)) {
                    # a symbol of another kind, such as the function float() for a type, is a different symbol
                    continue;
                }
            }
            filtered += entry;
        }

        list<string> parts = ();
        foreach hash<auto> entry in (filtered) {
            *string md = formatMetadataEntry(entry);
            if (md) {
                parts += md;
            }
        }

        return parts.size() ? parts.join("\n\n---\n\n") : NOTHING;
    }

    #! Map metadata symbol_type to ASTSymbolKind
    private static int metaSymbolTypeToKind(string symbol_type) {
        switch (symbol_type) {
            case "class": return ASTSymbolKind.Class;
            case "function": return ASTSymbolKind.Function;
            case "method": return ASTSymbolKind.Method;
            case "static_method": return ASTSymbolKind.Method;
            case "constant": return ASTSymbolKind.Constant;
            case "hashdecl": return ASTSymbolKind.Interface;
            case "enum": return ASTSymbolKind.Enum;
        }
        return 0;
    }

    #! Returns the Markdown hover of a declaration in the source
    /** @param info the hover info from Document::hoverInfo(): the signature in \c description and the doc comment
        in \c docComment

        @return the signature as code, followed by the documentation from the doc comment, in the format of the
        hover of builtin symbols

        @par Example:
        @code{.py}
# "```qore\nint size()\n```\n\nReturns the number of invoices"
string md = QLSServer::formatSourceHover({"description": "int size()", "docComment": "#! Returns the number of invoices"});
        @endcode
    */
    static string formatSourceHover(hash<auto> info) {
        return QLSServer::formatMetadataEntry({"signature": info.description}
            + QLSServer::parseDocComment(info.docComment)) ?? "";
    }

    #! Returns the documentation of a doc comment in the format of builtin metadata entries
    /** @param docComment the \c #! and \c /** comments of a declaration, as written in the source

        @return a hash with the keys of the documentation of builtin metadata entries that the comment has:
        \c description, \c params (with \c name and \c description keys), \c return_description, \c throws,
        \c since, \c see_also, \c notes, \c warnings, \c is_deprecated and \c deprecated_reason; the text is
        Markdown

        @par Example:
        @code{.py}
hash<auto> doc = QLSServer::parseDocComment("#! Posts an invoice\n#! @param inv the invoice");
# "the invoice"
string param_doc = doc.params[0].description;
        @endcode
    */
    static hash<auto> parseDocComment(*string docComment) {
        if (!docComment) {
            return {};
        }
        hash<auto> doc = QoreApiMetadata::DocCommentParser::parse(docComment);
        hash<auto> result = {};
        if (doc.description) {
            result.description = doc.description;
        }
        if (doc.params) {
            result.params = (map ("name": $1.key, "description": $1.value), doc.params.pairIterator());
        }
        if (doc.return_description) {
            result.return_description = doc.return_description;
        }
        if (doc.throws) {
            result.throws = doc.throws;
        }
        if (doc.since) {
            result.since = doc.since;
        }
        if (doc.see_also) {
            result.see_also = doc.see_also;
        }
        if (doc.notes) {
            result.notes = doc.notes;
        }
        if (doc.warnings) {
            result.warnings = doc.warnings;
        }
        if (exists doc.deprecated) {
            result.is_deprecated = True;
            if (doc.deprecated.typeCode() == NT_STRING) {
                result.deprecated_reason = doc.deprecated;
            }
        }
        return result;
    }

    #! Format a single metadata entry as Markdown for hover
    private static *string formatMetadataEntry(hash<auto> entry) {
        list<string> parts = ();

        # signature as fenced code block
        if (entry.signature) {
            parts += sprintf("```qore\n%s\n```", entry.signature);
        } else if (entry.symbol_type == "class") {
            string header = "class " + entry.full_name;
            if (entry.parents) {
                header += " inherits " + entry.parents.join(", ");
            }
            parts += sprintf("```qore\n%s\n```", header);
        } else if (entry.symbol_type == "constant") {
            string header = "const " + entry.full_name;
            if (entry.type_name) {
                header = entry.type_name + " " + header;
            }
            parts += sprintf("```qore\n%s\n```", header);
        } else if (entry.symbol_type == "hashdecl") {
            parts += sprintf("```qore\nhashdecl %s\n```", entry.full_name);
        } else if (entry.symbol_type == "enum") {
            parts += sprintf("```qore\nenum %s\n```", entry.full_name);
        }

        # description
        if (entry.description) {
            parts += string(entry.description);
        }

        # parameters table
        if (entry.params && entry.params.size()) {
            list<string> paramLines = ("", "**Parameters:**", "");
            foreach hash<auto> p in (entry.params) {
                # the parameters of doc comments have no types; their types are in the signature
                string line = p.type_name ? sprintf("- `%s %s`", p.type_name, p.name) : sprintf("- `%s`", p.name);
                if (p.default_value) {
                    line += sprintf(" = `%s`", p.default_value);
                }
                if (p.description) {
                    line += " — " + string(p.description);
                }
                paramLines += line;
            }
            parts += paramLines.join("\n");
        }

        # return description
        if (entry.return_description) {
            parts += sprintf("**Returns:** %s", entry.return_description);
        }

        # throws
        if (entry.throws && entry.throws.size()) {
            list<string> throwLines = ("**Throws:**",);
            foreach hash<auto> t in (entry.throws) {
                string line = sprintf("- `%s`", t.name);
                if (t.description) {
                    line += " — " + string(t.description);
                }
                throwLines += line;
            }
            parts += throwLines.join("\n");
        }

        # notes and warnings
        foreach string note in (entry.notes) {
            parts += sprintf("**Note:** %s", note);
        }
        foreach string warning in (entry.warnings) {
            parts += sprintf("**Warning:** %s", warning);
        }

        # annotations
        if (entry.see_also) {
            parts += sprintf("**See also:** %s", entry.see_also.join(", "));
        }
        if (entry.since) {
            parts += sprintf("**Since:** %s", entry.since);
        }
        if (entry.is_deprecated) {
            string dep = "**Deprecated**";
            if (entry.deprecated_reason) {
                dep += ": " + string(entry.deprecated_reason);
            }
            parts += dep;
        }

        return parts.size() ? parts.join("\n\n") : NOTHING;
    }

    #! "textDocument/references" method handler
    private *string meth_td_references(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::referenceParams(request, request.params);
        if (validation) {
            return validation;
        }

        if (ignoredUris{request.params.textDocument.uri}) {
            log(2, "'textDocument/references' request for ignored URI '%s'",
                request.params.textDocument.uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{request.params.textDocument.uri}) {
            return ErrorResponse::nonExistentDocument(request);
        }

        # find references in the open documents and the workspace
        Document doc = documents{request.params.textDocument.uri};
        bool includeDecl = request.params.context.includeDeclaration ?? False;
        *list<auto> references = findReferencesCrossDoc(doc, request.params.position, includeDecl);
        if (!exists references) {
            references = doc.findReferences(request.params.position, includeDecl);
        }
        return make_jsonrpc_response(jsonRpcVer, request.id, references ?? ());
    }

    #! Symbol kinds whose declarations contain local variables
    const CallableSymbolKinds = {
        ASTSymbolKind.Function: True,
        ASTSymbolKind.Method: True,
        ASTSymbolKind.Constructor: True,
    };

    #! Returns @ref True if the outer LSP range contains the inner range
    private:internal static bool rangeContains(hash<auto> outer, hash<auto> inner) {
        return (outer.start.line < inner.start.line
                || (outer.start.line == inner.start.line && outer.start.character <= inner.start.character))
            && (inner.end.line < outer.end.line
                || (inner.end.line == outer.end.line && inner.end.character <= outer.end.character));
    }

    #! Returns the symbols of a document as a tree of LSP \c DocumentSymbol hashes
    /** Symbols are nested by their ranges and named without namespace or class prefixes; \c selectionRange is the
        declared name.  Local variables of functions and methods are not included.
    */
    private:internal list<hash<auto>> getDocumentSymbolTree(Document doc) {
        *list<auto> symbols = doc.findSymbols(True, True);
        if (!symbols) {
            return ();
        }
        # symbols are in tree order, so the enclosing symbols of a symbol are the open ones that contain it
        list<int> parents = ();
        list<int> open = ();
        for (int i = 0; i < symbols.size(); ++i) {
            hash<auto> range = symbols[i].location.range;
            while (open && !QLSServer::rangeContains(symbols[open.last()].location.range, range)) {
                pop open;
            }
            push parents, open ? open.last() : -1;
            push open, i;
        }
        hash<string, list<int>> children = {};
        list<int> roots = ();
        for (int i = 0; i < symbols.size(); ++i) {
            int parent = parents[i];
            if (parent == -1) {
                push roots, i;
            } else if (symbols[i].kind != ASTSymbolKind.Variable || !CallableSymbolKinds{symbols[parent].kind}) {
                push children{parent}, i;
            }
        }
        code<hash<auto>(int)> makeSymbol;
        makeSymbol = hash<auto> sub (int i) {
            hash<auto> sym = symbols[i];
            hash<auto> range = sym.location.range;
            *hash<auto> namePos = doc.findNamePosition(sym.name, range);
            hash<auto> selectionRange = namePos
                ? {"start": namePos, "end": namePos + {"character": namePos.character + sym.name.length()}}
                : {"start": range.start, "end": range.start};
            return {
                "name": sym.name,
                "kind": LspDocumentSymbolKindMap{string(sym.kind)} ?? 1,
                "range": range,
                "selectionRange": selectionRange,
                "children": map makeSymbol($1), children{i} ?? (),
            };
        };
        return map makeSymbol($1), roots;
    }

    #! "textDocument/documentSymbol" method handler
    private softlist<auto> meth_td_documentSymbol(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        # extract params hashes from the params key
        list<auto> paramsList;
        if (request.params.typeCode() == NT_LIST) {
            foreach auto p in (request.params) {
                if (p && p.typeCode() == NT_HASH) {
                    paramsList += p;
                }
            }
        } else if (request.params.typeCode() == NT_HASH) {
            paramsList += request.params;
        } else {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is not an array or object");
        }

        # go through the params hashes
        list<auto> responses;
        foreach hash<auto> params in (paramsList) {
            *string validation = ParamValidator::textDocumentIdentifier(request, params);
            if (validation) {
                return validation;
            }

            if (ignoredUris{params.textDocument.uri}) {
                log(2, "'textDocument/documentSymbol' request for ignored URI '%s'",
                    params.textDocument.uri);
                responses += make_jsonrpc_response(jsonRpcVer, request.id, ());
                continue;
            }

            if (!exists documents{params.textDocument.uri}) {
                responses += ErrorResponse::nonExistentDocument(request);
                continue;
            }

            # find document symbols
            Document doc = documents{params.textDocument.uri};

            *list<auto> ret;
            switch (params.retType) {
                case 'node_info':
                    ret = doc.getNodesInfo();
                    break;
                default: {
                    # the extension API asks for the flat list with an explicit retType
                    if (!params.retType && clientCapabilities.textDocument.documentSymbol
                            .hierarchicalDocumentSymbolSupport) {
                        ret = getDocumentSymbolTree(doc);
                        break;
                    }
                    ret = doc.findSymbols();
                    if (ret) {
                        for (int i = 0; i < ret.size(); ++i) {
                            ret[i] = ret[i] + {
                                "kind": LspDocumentSymbolKindMap{string(ret[i].kind)} ?? 1,
                            };
                        }
                    }
                }
            }
            responses += make_jsonrpc_response(jsonRpcVer, request.id, ret ?? ());
            continue;
        }
        return responses;
    }

    #! LSP CompletionItemKind constants
    const LspCompletionItemKind = {
        "keyword": 14,
        "function": 3,
        "class": 7,
        "variable": 6,
        "constant": 21,
        "namespace": 9,
        "method": 2,
        "member": 5,
        "hashdecl": 22,
        "enum": 13,
        "enum_value": 20,
        "type_parameter": 25,
    };

    #! "textDocument/completion" method handler
    private *string meth_td_completion(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        if (ignoredUris{request.params.textDocument.uri}) {
            log(2, "'textDocument/completion' request for ignored URI '%s'",
                request.params.textDocument.uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "isIncomplete": False,
                "items": (),
            });
        }

        if (!exists documents{request.params.textDocument.uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "isIncomplete": False,
                "items": (),
            });
        }

        # get the document
        Document doc = documents{request.params.textDocument.uri};

        # Extract current line text up to cursor
        int line = request.params.position.line;
        int col = request.params.position.character;
        *string lineText = doc.getLine(line);
        string input = lineText && col <= lineText.length() ? lineText.substr(0, col) : "";

        # Create provider + engine for this request
        CSTCompletionProvider provider(doc, request.params.position, metaByName, metaClassByName,
            metaPrefixIndex, builtinResolver, bool sub (string name) {
                return isSourceSymbolName(name);
            });
        QoreCodeCompletion::CompletionEngine engine(provider);

        # Get completions
        list<hash<QoreCodeCompletion::CompletionItem>> items = engine.complete(input);

        # Convert to LSP format
        hash<auto> itemCaps = clientCapabilities.textDocument.completion.completionItem ?? {};
        bool snippets = itemCaps.snippetSupport ?? False;
        bool markdown = (itemCaps.documentationFormat ?? ()).contains("markdown");
        # the commands that show parameter hints and suggestions after inserting an item are VS Code commands
        bool editorCommands = clientName =~ /visual studio code|vscodium|code - oss/i;
        list<hash<auto>> lspItems = map QLSServer::makeCompletionItem($1, snippets, markdown, editorCommands), items;

        return make_jsonrpc_response(jsonRpcVer, request.id, {
            "isIncomplete": False,
            "items": lspItems,
        });
    }

    #! Returns an LSP \c CompletionItem for a completion
    /** @param item the completion
        @param snippets whether the client supports snippets; callables with arguments are then inserted with
        parentheses and the cursor between them; callables without arguments are always inserted with parentheses
        @param markdown whether the client supports Markdown documentation; the documentation is otherwise converted
        to plain text
        @param editorCommands whether the client is VS Code or a compatible editor, whose commands show parameter
        hints after a callable and suggestions after a namespace are inserted

        @return the LSP completion item
    */
    static hash<auto> makeCompletionItem(hash<QoreCodeCompletion::CompletionItem> item, bool snippets, bool markdown,
            bool editorCommands) {
        hash<auto> lspItem = {
            "label": item.label,
            "kind": LspCompletionItemKind{item.kind} ?? 1,
            "data": {
                "name": item.label,
                "symbolKind": item.kind,
            },
        };
        if (item.builtinName) {
            # identifies the builtin symbol whose documentation completionItem/resolve adds
            lspItem.data.builtinName = item.builtinName;
        }
        if (exists item.detail) {
            lspItem.detail = item.detail;
        }
        if (item.documentation) {
            # a string is plain text
            lspItem.documentation = markdown
                ? {"kind": "markdown", "value": item.documentation}
                : QLSServer::markdownToPlainText(item.documentation);
        }
        if (item.isCallable && item.noArgsOnly) {
            # nothing to enter between the parentheses
            lspItem.insertText = item.label + "()";
        } else if (item.isCallable) {
            if (snippets) {
                # the cursor is placed between the parentheses
                lspItem.insertText = QLSServer::escapeSnippet(item.label) + "($0)";
                lspItem.insertTextFormat = InsertTextFormat.Snippet;
            } else {
                lspItem.insertText = item.label + "(";
            }
            if (editorCommands) {
                lspItem.command = {
                    "title": "Show parameter hints",
                    "command": "editor.action.triggerParameterHints",
                };
            }
        } else if (item.kind == "namespace") {
            lspItem.insertText = item.label + "::";
            if (editorCommands) {
                lspItem.command = {"title": "Show suggestions", "command": "editor.action.triggerSuggest"};
            }
        } else {
            lspItem.insertText = item.label;
        }
        return lspItem;
    }

    #! LSP InsertTextFormat values
    const InsertTextFormat = {
        "PlainText": 1,
        "Snippet": 2,
    };

    #! Returns the text with the characters that have a meaning in LSP snippets escaped
    private:internal static string escapeSnippet(string text) {
        # a literal backslash before the matched character
        return regex_subst(text, "([\\\\$}])", "\\\\$1", RE_Global);
    }

    #! "completionItem/resolve" method handler
    /** Adds the documentation of the builtin symbol that a completion item completes, which the item identifies by
        its qualified name; items of the symbols in the source code have their documentation already, and other
        items are returned as they are.

        @param request LSP request with params: the CompletionItem to resolve
        @return JSON-RPC response with enriched CompletionItem
    */
    private *string meth_completionItem_resolve(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> item = request.params;

        # if already has documentation, return as-is
        if (item.documentation) {
            return make_jsonrpc_response(jsonRpcVer, request.id, item);
        }

        # only the symbol that the item completes is documented: another symbol with the same name, such as a
        # builtin method with the name of a member of a class in the source, is a different symbol
        auto builtinName = item.data.typeCode() == NT_HASH ? item.data.builtinName : NOTHING;
        if (builtinName.typeCode() == NT_STRING && metaByQualifiedName{builtinName}) {
            *string doc = formatMetadataEntry(metaByQualifiedName{builtinName});
            if (doc) {
                item.documentation = QLSServer::makeDocumentation(doc,
                    clientCapabilities.textDocument.completion.completionItem.documentationFormat);
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, item);
    }

    #! "textDocument/onTypeFormatting" method handler
    /** Handles auto-indent on Enter and auto-dedent on closing brace.
        @param request LSP request with params: textDocument, position, ch, options
        @return JSON-RPC response with TextEdit[] or empty list
    */
    private *string meth_td_onTypeFormatting(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        if (!request.params.hasKey("textDocument") || !request.params.hasKey("position")
                || !request.params.hasKey("ch")) {
            return ErrorResponse::invalidRequest(request,
                "required attributes 'textDocument', 'position', and 'ch' are missing");
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/onTypeFormatting' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        string ch = request.params.ch;
        int line = request.params.position.line;

        if (ch == "}") {
            # Auto-dedent: if the line up to the } is all whitespace, reduce indent by one level
            *string lineText = doc.getLine(line);
            if (!lineText) {
                return make_jsonrpc_response(jsonRpcVer, request.id, ());
            }

            int charPos = request.params.position.character;
            # The character position is after the }, so the prefix is everything before it
            int prefixLen = charPos > 0 ? charPos - 1 : 0;
            string prefix = prefixLen > 0 ? lineText.substr(0, prefixLen) : "";

            # Only dedent if the prefix is all whitespace
            int indentSize = QoreCodeFormat::SourceEmitter::INDENT_STR.length();
            if (prefix.regex("^\\s*$") && prefix.length() >= indentSize) {
                int desiredSpaces = prefix.length() - indentSize;
                if (desiredSpaces < 0) {
                    desiredSpaces = 0;
                }
                list<auto> edits = ({
                    "range": {
                        "start": {"line": line, "character": 0},
                        "end": {"line": line, "character": prefixLen},
                    },
                    "newText": strmul(" ", desiredSpaces),
                },);
                return make_jsonrpc_response(jsonRpcVer, request.id, edits);
            }

            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        } else if (ch == "\n") {
            # Auto-indent: calculate indent level from all code up to the previous line
            if (line < 1) {
                return make_jsonrpc_response(jsonRpcVer, request.id, ());
            }

            *string docText = doc.getText();
            if (!docText) {
                return make_jsonrpc_response(jsonRpcVer, request.id, ());
            }

            list<string> allLines = docText.split("\n");
            # Take lines 0 through line-1 (the code before the new line)
            int prevLineCount = line < allLines.size() ? line : allLines.size();
            string codeUpToHere = (extract allLines, 0, prevLineCount).join("\n");

            int indent = QoreCodeFormat::CodeFormatter::calculateIndentLevel(codeUpToHere);
            if (indent > 0) {
                string indentText = strmul(QoreCodeFormat::SourceEmitter::INDENT_STR, indent);
                list<auto> edits = ({
                    "range": {
                        "start": {"line": line, "character": 0},
                        "end": {"line": line, "character": 0},
                    },
                    "newText": indentText,
                },);
                return make_jsonrpc_response(jsonRpcVer, request.id, edits);
            }

            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, ());
    }

    #! "textDocument/formatting" method handler
    /** Formats the entire document using QoreCodeFormat::CodeFormatter.
        @param request LSP request with params: textDocument, options
        @return JSON-RPC response with TextEdit[] or empty list
    */
    private *string meth_td_formatting(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/formatting' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *string text = doc.getText();
        if (!text || text.empty()) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # Format the text
        string formatted;
        try {
            QoreCodeFormat::CodeFormatter fmt();
            formatted = fmt.format(text);
        } catch (hash<ExceptionInfo> ex) {
            log(1, "formatting failed: %s: %s", ex.err, ex.desc);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # If formatted text is the same as original, return empty list
        if (formatted == text) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # Build a single TextEdit replacing the entire document
        list<string> lines = text.split("\n");
        int lastLine = lines.size() - 1;
        int lastLineLen = lines[lastLine].length();

        list<auto> edits = ({
            "range": {
                "start": {"line": 0, "character": 0},
                "end": {"line": lastLine, "character": lastLineLen},
            },
            "newText": formatted,
        },);

        return make_jsonrpc_response(jsonRpcVer, request.id, edits);
    }

    #! Returns the range of the identifier at a position of a document, or @ref nothing if there is none
    static *hash<auto> getIdentifierRange(Document doc, hash<auto> position) {
        *string line = doc.getLine(position.line);
        if (!line) {
            return NOTHING;
        }
        int col = position.character;
        code<bool(int)> isWordChar = bool sub (int i) {
            return i >= 0 && i < line.size() && line[i] =~ /^[A-Za-z0-9_]$/;
        };
        if (!isWordChar(col)) {
            # the position may be just after the identifier
            if (!isWordChar(col - 1)) {
                return NOTHING;
            }
            --col;
        }
        int start = col;
        while (isWordChar(start - 1)) {
            --start;
        }
        int end = col + 1;
        while (isWordChar(end)) {
            ++end;
        }
        # identifiers do not start with a digit
        if (line[start] =~ /^[0-9]$/) {
            return NOTHING;
        }
        return {
            "start": {"line": position.line, "character": start},
            "end": {"line": position.line, "character": end},
        };
    }

    #! Returns the text of a range on one line of a document, or @ref nothing if it is not on one line
    static *string getRangeText(Document doc, hash<auto> range) {
        if (range.start.line != range.end.line) {
            return NOTHING;
        }
        *string line = doc.getLine(range.start.line);
        return line ? line.substr(range.start.character, range.end.character - range.start.character) : NOTHING;
    }

    #! Returns the innermost function, method or constructor declaration that contains a position
    /** @param doc the document to search
        @param position the LSP position in the document

        @return the symbol with its \c name and \c location, or @ref nothing if the position is not in one
    */
    static *hash<auto> getEnclosingCallable(Document doc, hash<auto> position) {
        *hash<auto> ret;
        foreach hash<auto> sym in (doc.findSymbols(True, True) ?? ()) {
            if (CallableSymbolKinds{sym.kind} && QLSServer::rangeContains(sym.location.range,
                    {"start": position, "end": position})
                    && (!ret || QLSServer::rangeContains(ret.location.range, sym.location.range))) {
                ret = sym;
            }
        }
        return ret;
    }

    #! Returns the definition of the local variable or parameter at a position
    /** @param doc the document to search
        @param position the LSP position in the document

        @return a hash with \c def (the range of the declared name) and \c callable (the function, method or
        constructor that declares it), or @ref nothing if the identifier at the position is not a local variable
        or parameter
    */
    static *hash<auto> getLocalDefinition(Document doc, hash<auto> position) {
        *hash<auto> def;
        *list<auto> defs = doc.resolveDefinition(position);
        if (defs) {
            if (defs[0].uri && defs[0].uri != doc.getUri()) {
                return NOTHING;
            }
            def = defs[0].range;
            # a variable is declared with the name that it is used with; this excludes keywords
            *hash<auto> used = QLSServer::getIdentifierRange(doc, position);
            if (!used || QLSServer::getRangeText(doc, used) != QLSServer::getRangeText(doc, def)) {
                return NOTHING;
            }
        } else {
            # a declaration has no definition elsewhere; the name must be a variable or parameter in scope, which
            # excludes type names and functions defined in other files
            def = QLSServer::getIdentifierRange(doc, position);
            if (!def) {
                return NOTHING;
            }
            string name = doc.getLine(position.line).substr(def.start.character,
                def.end.character - def.start.character);
            if (!(select doc.findScopeSymbolsDetailed(position) ?? (),
                    $1.name == name && $1.kind == ASTSymbolKind.Variable)) {
                return NOTHING;
            }
        }
        *hash<auto> callable = QLSServer::getEnclosingCallable(doc, def.start);
        if (!callable) {
            return NOTHING;
        }
        # the name of the function itself is not local
        *hash<auto> namePos = doc.findNamePosition(callable.name, callable.location.range);
        if (namePos && namePos == def.start) {
            return NOTHING;
        }
        return {"def": def, "callable": callable};
    }

    #! Returns the ranges of the occurrences of the local variable or parameter at a position
    /** Only occurrences in the same function that refer to the same declaration are returned, so variables with
        the same name in other functions or scopes are not included.

        @param doc the document to search
        @param position the LSP position in the document

        @return the ranges, or @ref nothing if the identifier at the position is not a local variable or parameter
    */
    static *list<hash<auto>> getLocalOccurrences(Document doc, hash<auto> position) {
        *hash<auto> local = QLSServer::getLocalDefinition(doc, position);
        if (!local) {
            return NOTHING;
        }
        list<hash<auto>> ranges = ();
        foreach hash<auto> ref in (doc.findReferences(local.def.start, True) ?? ()) {
            if (!QLSServer::rangeContains(local.callable.location.range, ref.range)) {
                continue;
            }
            if (ref.range == local.def) {
                push ranges, ref.range;
                continue;
            }
            *list<auto> defs = doc.resolveDefinition(ref.range.start);
            if (defs && defs[0].range == local.def) {
                push ranges, ref.range;
            }
        }
        return ranges ?: NOTHING;
    }

    #! "textDocument/linkedEditingRange" method handler
    /** Returns the occurrences of a local variable or parameter, so that they are edited together.
    */
    private *string meth_td_linkedEditingRange(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }
        string uri = request.params.textDocument.uri;
        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }
        *list<hash<auto>> ranges = QLSServer::getLocalOccurrences(documents{uri}, request.params.position);
        return make_jsonrpc_response(jsonRpcVer, request.id, ranges
            ? {"ranges": ranges, "wordPattern": "[A-Za-z_][A-Za-z0-9_]*"}
            : NOTHING);
    }

    #! "textDocument/inlineValue" method handler
    /** Returns variable lookups for the local variables and parameters used in the visible lines of the function
        where the debugger stopped, up to the stopped line.
    */
    private *string meth_td_inlineValue(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }
        string uri = request.params.textDocument.uri;
        *hash<auto> stopped = request.params.context.stoppedLocation;
        if (ignoredUris{uri} || !exists documents{uri} || stopped.start.line.typeCode() != NT_INT
                || request.params.range.start.line.typeCode() != NT_INT) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }
        return make_jsonrpc_response(jsonRpcVer, request.id,
            QLSServer::getInlineValues(documents{uri}, request.params.range, stopped));
    }

    #! Returns LSP \c InlineValueVariableLookup hashes for the local variables and parameters before a stop
    /** @param doc the document
        @param range the visible range
        @param stopped the range where the debugger stopped

        @return the variable lookups for the occurrences of local variables and parameters of the function that
        contains the stopped location, in the visible lines up to the stopped line
    */
    static list<hash<auto>> getInlineValues(Document doc, hash<auto> range, hash<auto> stopped) {
        *hash<auto> callable = QLSServer::getEnclosingCallable(doc, stopped.start);
        if (!callable) {
            return ();
        }
        hash<auto> callableRange = callable.location.range;
        int first = max(range.start.line, callableRange.start.line);
        int last = min(range.end.line, stopped.start.line);
        list<hash<auto>> values = ();
        for (int line = first; line <= last; ++line) {
            *string text = doc.getLine(line);
            if (!text) {
                continue;
            }
            for (int i = 0; i < text.length(); ++i) {
                # the start of each identifier
                if (text[i] !~ /^[A-Za-z_]$/ || (i && text[i - 1] =~ /^[A-Za-z0-9_$]$/)) {
                    continue;
                }
                hash<auto> position = {"line": line, "character": i};
                *hash<auto> local = QLSServer::getLocalDefinition(doc, position);
                *hash<auto> identifier = QLSServer::getIdentifierRange(doc, position);
                if (local && identifier && local.callable.location.range == callableRange) {
                    push values, {
                        "range": identifier,
                        "variableName": text.substr(identifier.start.character,
                            identifier.end.character - identifier.start.character),
                        "caseSensitiveLookup": True,
                    };
                }
                i = identifier ? identifier.end.character - 1 : i;
            }
        }
        return values;
    }

    #! "textDocument/rangeFormatting" method handler
    /** Formats the document and returns the changed lines that overlap the range, as the formatter needs the
        whole document.
    */
    private *string meth_td_rangeFormatting(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }
        if (request.params.range.start.line.typeCode() != NT_INT
                || request.params.range.end.line.typeCode() != NT_INT) {
            return ErrorResponse::invalidParams(request,
                "required attribute 'range' with 'start' and 'end' is missing");
        }
        string uri = request.params.textDocument.uri;
        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }
        *string text = documents{uri}.getText();
        if (!text) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }
        string formatted;
        try {
            QoreCodeFormat::CodeFormatter fmt();
            formatted = fmt.format(text);
        } catch (hash<ExceptionInfo> ex) {
            log(1, "formatting failed: %s: %s", ex.err, ex.desc);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }
        return make_jsonrpc_response(jsonRpcVer, request.id,
            QLSServer::getRangeFormattingEdits(text, formatted, request.params.range));
    }

    #! Returns the edits of a formatted document that overlap a range
    /** @param text the document text
        @param formatted the formatted document text
        @param range the LSP range to format; a range that ends at the start of a line does not include that line

        @return the LSP text edits for the changed lines that overlap the range
    */
    static list<hash<auto>> getRangeFormattingEdits(string text, string formatted, hash<auto> range) {
        int first = range.start.line;
        int last = range.end.line;
        if (last > first && !range.end.character) {
            --last;
        }
        code<bool(hash<LineHunk>)> overlaps = bool sub (hash<LineHunk> h) {
            # lines inserted between two lines belong to the range if the line after them is in it
            return h.oldStart <= last && (h.oldEnd > first || (h.oldEnd == h.oldStart && h.oldStart >= first));
        };
        return TextDiff::getTextEdits(text, formatted, overlaps);
    }

    #! "textDocument/documentHighlight" method handler
    /** Highlights all occurrences of the symbol under the cursor.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with DocumentHighlight[] or empty list
    */
    private *string meth_td_documentHighlight(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/documentHighlight' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *list<auto> references = doc.findReferences(request.params.position, True);
        if (!references) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # DocumentHighlightKind: Text=1, Read=2, Write=3
        list<auto> highlights = ();
        foreach hash<auto> ref in (references) {
            highlights += {"range": ref.range, "kind": 1};
        }
        return make_jsonrpc_response(jsonRpcVer, request.id, highlights);
    }

    #! "textDocument/signatureHelp" method handler
    /** Provides signature help for function/method calls.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with SignatureHelp or empty signatures
    */
    private *string meth_td_signatureHelp(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/signatureHelp' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        Document doc = documents{uri};
        int line = request.params.position.line;
        int col = request.params.position.character;

        *string lineText = doc.getLine(line);
        if (!lineText) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        string prefix = col <= lineText.length() ? lineText.substr(0, col) : lineText;

        # Walk backwards to find the unbalanced ( and count commas
        int depth = 0;
        int commaCount = 0;
        int parenPos = -1;
        for (int i = prefix.length() - 1; i >= 0; i--) {
            string ch = prefix[i];
            if (ch == ")") {
                depth++;
            } else if (ch == "(") {
                if (depth == 0) {
                    parenPos = i;
                    break;
                }
                depth--;
            } else if (ch == "," && depth == 0) {
                commaCount++;
            }
        }

        if (parenPos < 0) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        # Extract the callable name before the (
        string beforeParen = prefix.substr(0, parenPos);
        beforeParen =~ s/\s+$//;  # trim trailing whitespace
        if (beforeParen.empty()) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        # Extract the function/method name token
        # Handle: name(, obj.method(, Ns::func(
        # Use extraction operator (=~ x//) to safely capture groups
        string funcName;
        *string target;
        bool isDotAccess = False;
        bool isScopeAccess = False;

        *list<auto> dotMatch = (beforeParen =~ x/\.(\w+)$/);
        *list<auto> scopeMatch = dotMatch ? NOTHING : (beforeParen =~ x/((?:\w+::)*\w+)::(\w+)$/);
        # the position of the end of the receiver of a method, for its type
        int receiverCharacter = -1;
        *list<auto> plainMatch = !dotMatch && !scopeMatch ? (beforeParen =~ x/(\w+)$/) : NOTHING;

        if (dotMatch) {
            funcName = dotMatch[0];
            isDotAccess = True;
            # Extract the target (before the dot)
            int dotPos = beforeParen.rfind(".");
            string beforeDot = beforeParen.substr(0, dotPos);
            beforeDot =~ s/\s+$//;
            receiverCharacter = beforeDot.length() - 1;
            *list<auto> targetMatch = (beforeDot =~ x/(\w+)$/);
            if (targetMatch) {
                target = targetMatch[0];
            }
        } else if (scopeMatch) {
            target = scopeMatch[0];
            funcName = scopeMatch[1];
            isScopeAccess = True;
        } else if (plainMatch) {
            funcName = plainMatch[0];
        } else {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        string argumentPrefix = prefix.substr(parenPos + 1);
        int minimumParamCount = commaCount + (argumentPrefix =~ /\S/ ? 1 : 0);

        # Look up the callable
        *list<hash<auto>> params;
        *string returnType;
        # the doc comment of a callable in the source
        *string sourceDocComment;

        if (isDotAccess && target) {
            # Look up the variable in scope symbols to find its declared type
            *string typeName;
            *list<auto> scopeSymbols = doc.findScopeSymbolsDetailed({
                "line": line,
                "character": col,
            });
            if (scopeSymbols) {
                foreach hash<auto> sym in (scopeSymbols) {
                    if (sym.name == target && sym.typeName) {
                        typeName = sym.typeName;
                        break;
                    }
                }
            }
            if (!typeName) {
                # Fall back to the target name itself as a type name
                typeName = target;
            }
            *list<auto> members = doc.findTypeMembers(typeName, True);
            if (members) {
                foreach hash<auto> sym in (members) {
                    if (sym.name == funcName
                            && (sym.kind == ASTSymbolKind.Method
                                || sym.kind == ASTSymbolKind.Function
                                || sym.kind == ASTSymbolKind.Constructor)
                            && (sym.params ? sym.params.size() : 0) >= minimumParamCount) {
                        params = sym.params ?? ();
                        returnType = sym.returnType;
                        sourceDocComment = sym.docComment;
                        break;
                    }
                }
            }
        } else if (isScopeAccess && target) {
            *list<auto> members = doc.findTypeMembers(target, True);
            if (members) {
                foreach hash<auto> sym in (members) {
                    if (sym.name == funcName
                            && (sym.kind == ASTSymbolKind.Method
                                || sym.kind == ASTSymbolKind.Function
                                || sym.kind == ASTSymbolKind.Constructor)
                            && (sym.params ? sym.params.size() : 0) >= minimumParamCount) {
                        params = sym.params ?? ();
                        returnType = sym.returnType;
                        sourceDocComment = sym.docComment;
                        break;
                    }
                }
            }
        } else {
            # Plain function name — search scope symbols
            *list<auto> symbols = doc.findScopeSymbolsDetailed(request.params.position);
            if (symbols) {
                foreach hash<auto> sym in (symbols) {
                    if (sym.name == funcName
                            && (sym.kind == ASTSymbolKind.Method
                                || sym.kind == ASTSymbolKind.Function
                                || sym.kind == ASTSymbolKind.Constructor)
                            && (sym.params ? sym.params.size() : 0) >= minimumParamCount) {
                        params = sym.params ?? ();
                        returnType = sym.returnType;
                        sourceDocComment = sym.docComment;
                        break;
                    }
                }
            }
        }

        # the documentation of a callable in the source is in its doc comment
        *string methodDoc;
        if (sourceDocComment) {
            hash<auto> doc_info = QLSServer::parseDocComment(sourceDocComment);
            methodDoc = doc_info.description;
            hash<string, string> paramDocs = map {$1.name: $1.description}, doc_info.params;
            params = map $1 + {"description": paramDocs{$1.name}}, params;
        }

        # metadata fallback for builtins
        if (!exists params && builtinMetadata) {
            *hash<auto> metaInfo;
            BuiltinSourceNameCheck isSourceName = bool sub (string name) {
                return isSourceSymbolName(name);
            };
            # whether the callable was resolved with the builtin type of its receiver or its namespace
            bool resolved = False;
            if (isDotAccess && receiverCharacter >= 0 && builtinResolver) {
                # methods of builtin types, resolved from the receiver expression, such as "now().format("
                *list<hash<AstExpressionLink>> chain = doc.getExpressionChain({
                    "line": line,
                    "character": receiverCharacter,
                });
                *hash<BuiltinType> type = chain ? builtinResolver.resolve(chain, isSourceName).type : NOTHING;
                if (type) {
                    metaInfo = QLSServer::selectOverload(builtinResolver.getMethods(type, funcName),
                        minimumParamCount);
                    resolved = True;
                }
            } else if (isScopeAccess && builtinResolver) {
                # functions in builtin namespaces, such as "Qore::printf("
                metaInfo = QLSServer::selectOverload(builtinResolver.resolve((<AstExpressionLink>{
                    "kind": "name",
                    "name": target + "::" + funcName,
                    "call": True,
                    "range": {},
                },), isSourceName).entries ?? (), minimumParamCount);
                resolved = exists metaInfo;
            }
            if (resolved) {
                # the callable was resolved with the builtin types
            } else if (isDotAccess && target) {
                # resolve type from scope symbols
                *string typeName;
                *list<auto> scopeSymbols2 = doc.findScopeSymbolsDetailed({
                    "line": line,
                    "character": col,
                });
                if (scopeSymbols2) {
                    foreach hash<auto> sym in (scopeSymbols2) {
                        if (sym.name == target && sym.typeName) {
                            typeName = sym.typeName;
                            break;
                        }
                    }
                }
                if (!typeName) {
                    typeName = target;
                }
                metaInfo = findMethodInMetadata(typeName, funcName, minimumParamCount);
            } else if (isScopeAccess && target) {
                metaInfo = findMethodInMetadata(target, funcName, minimumParamCount);
            } else {
                metaInfo = findFunctionInMetadata(funcName, minimumParamCount);
            }

            if (metaInfo) {
                methodDoc = metaInfo.description;
                returnType = metaInfo.return_type;
                # build params from metadata
                params = ();
                if (metaInfo.params) {
                    foreach hash<auto> mp in (metaInfo.params) {
                        params += {
                            "typeName": mp.type_name ?? "auto",
                            "name": mp.name,
                            "defaultVal": mp.default_value,
                            "description": mp.description,
                        };
                    }
                }
            }
        }

        if (!exists params) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {
                "signatures": (),
                "activeSignature": 0,
                "activeParameter": 0,
            });
        }

        # Build SignatureInformation; the documentation is in a format that the client supports
        auto docFormats = clientCapabilities.textDocument.signatureHelp.signatureInformation.documentationFormat;
        list<string> paramLabels = ();
        list<hash<auto>> paramInfos = ();
        foreach hash<auto> p in (params) {
            string plabel = p.typeName ? (p.typeName + " " + p.name) : p.name;
            if (p.defaultVal) {
                plabel += " = " + p.defaultVal;
            }
            paramLabels += plabel;
            if (p.description) {
                paramInfos += {
                    "label": plabel,
                    "documentation": QLSServer::makeDocumentation(string(p.description), docFormats),
                };
            } else {
                paramInfos += {"label": plabel};
            }
        }

        string sigLabel = funcName + "(" + paramLabels.join(", ") + ")";
        if (returnType) {
            sigLabel += " returns " + returnType;
        }

        hash<auto> signature = {
            "label": sigLabel,
            "parameters": paramInfos,
        };
        if (methodDoc) {
            signature.documentation = QLSServer::makeDocumentation(string(methodDoc), docFormats);
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, {
            "signatures": (signature,),
            "activeSignature": 0,
            "activeParameter": paramInfos.size()
                ? (commaCount < paramInfos.size() ? commaCount : paramInfos.size() - 1)
                : 0,
        });
    }

    #! Returns the first overload with at least the given number of parameters
    private:internal static *hash<auto> selectOverload(list<hash<auto>> overloads, int minimumParamCount) {
        foreach hash<auto> entry in (overloads) {
            if ((entry.params ? entry.params.size() : 0) >= minimumParamCount) {
                return entry;
            }
        }
        return NOTHING;
    }

    #! Find a method in builtin metadata by class name and method name
    private *hash<auto> findMethodInMetadata(string className, string methodName,
            int minimumParamCount = 0) {
        *hash<auto> ci = metaClassByName{className};
        if (!ci) {
            return NOTHING;
        }
        # search instance methods first, then static
        foreach hash<auto> m in (ci.instance_methods) {
            if (m.name == methodName) {
                if ((m.params ? m.params.size() : 0) >= minimumParamCount) {
                    return m;
                }
            }
        }
        foreach hash<auto> m in (ci.static_methods) {
            if (m.name == methodName) {
                if ((m.params ? m.params.size() : 0) >= minimumParamCount) {
                    return m;
                }
            }
        }
        return NOTHING;
    }

    #! Find a function in builtin metadata by name
    private *hash<auto> findFunctionInMetadata(string funcName, int minimumParamCount = 0) {
        *list<hash<auto>> entries = metaByName{funcName};
        if (!entries) {
            return NOTHING;
        }
        foreach hash<auto> entry in (entries) {
            if (entry.symbol_type == "function") {
                if ((entry.params ? entry.params.size() : 0) >= minimumParamCount) {
                    return entry;
                }
            }
        }
        return NOTHING;
    }

    #! "textDocument/foldingRange" method handler
    /** Provides folding ranges for the document.
        @param request LSP request with params: textDocument
        @return JSON-RPC response with FoldingRange[]
    */
    private *string meth_td_foldingRange(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/foldingRange' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *list<auto> ranges = doc.foldingRanges();
        return make_jsonrpc_response(jsonRpcVer, request.id, ranges ?? ());
    }

    #! "textDocument/selectionRange" method handler
    /** Provides smart selection ranges using AST node ancestry.
        @param request LSP request with params: textDocument, positions
        @return JSON-RPC response with SelectionRange[] (nested parent chain)
    */
    private *string meth_td_selectionRange(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::selectionRangeParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/selectionRange' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};

        list<auto> result = ();
        foreach hash<auto> pos in (request.params.positions) {
            *list<auto> ancestors = doc.findNodeAndParents(pos);
            if (!ancestors) {
                # No node found — return a zero-width range at the requested position
                result += {
                    "range": {
                        "start": {"line": pos.line, "character": pos.character},
                        "end": {"line": pos.line, "character": pos.character},
                    },
                };
                continue;
            }

            # Build the nested SelectionRange chain from outermost to innermost
            # ancestors[0] is innermost, ancestors[last] is root
            *hash<auto> selRange;
            for (int i = ancestors.size() - 1; i >= 0; i--) {
                selRange = {
                    "range": ancestors[i].range,
                    "parent": selRange,
                };
            }
            result += selRange;
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! Set of primitive type names that have no navigable type declaration
    const PrimitiveTypes = {
        "int": True, "float": True, "number": True, "string": True,
        "bool": True, "boolean": True, "binary": True, "date": True,
        "hash": True, "list": True, "auto": True, "any": True,
        "nothing": True, "null": True, "softint": True, "softfloat": True,
        "softnumber": True, "softstring": True, "softbool": True,
        "softdate": True, "softlist": True, "timeout": True, "code": True,
        "data": True, "reference": True, "object": True, "void": True,
    };

    #! Returns the name of the class or type of a type without its nullability and its type arguments
    /** @param typeName a type, such as \c "*Item" or \c "Stack<int>"

        @return the name of the class or type, such as \c "Item" or \c "Stack"

        @par Example:
        @code{.py}
# "Stack"
string name = QLSServer::getBaseTypeName("*Stack<int>");
        @endcode
    */
    static string getBaseTypeName(string typeName) {
        if (typeName[0] == "*") {
            typeName = typeName.substr(1);
        }
        int angleBracket = typeName.find("<");
        if (angleBracket >= 0) {
            typeName = typeName.substr(0, angleBracket);
        }
        return typeName;
    }

    #! "textDocument/typeDefinition" method handler
    /** Jumps from a variable/parameter to its type's declaration.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with Location[] or empty
    */
    private *string meth_td_typeDefinition(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/typeDefinition' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};

        # Get the type of the symbol at position
        *string typeName = doc.getSymbolType(request.params.position);
        if (!typeName || PrimitiveTypes{typeName}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # "*Item" -> "Item", "hash<string>" -> "hash"
        typeName = QLSServer::getBaseTypeName(typeName);

        # Check again after stripping
        if (PrimitiveTypes{typeName}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # Search for type declaration across already parsed documents first.
        list<auto> symbols = findWorkspaceSymbols(typeName, True);

        # Filter to declaration types only (class, hashdecl, typedef, enum)
        list<auto> result = ();
        foreach hash<auto> sym in (symbols) {
            if (sym.kind == ASTSymbolKind.Class
                    || sym.kind == ASTSymbolKind.Interface  # hashdecl
                    || sym.kind == ASTSymbolKind.Enum
                    || sym.kind == ASTSymbolKind.Namespace) {
                result += sym.location;
            }
        }

        if (!result.empty()) {
            return make_jsonrpc_response(jsonRpcVer, request.id, result);
        }

        symbols = findStdModuleSymbols(typeName, "typeDefinition: " + typeName);
        foreach hash<auto> sym in (symbols) {
            if (sym.kind == ASTSymbolKind.Class
                    || sym.kind == ASTSymbolKind.Interface
                    || sym.kind == ASTSymbolKind.Enum
                    || sym.kind == ASTSymbolKind.Namespace) {
                result += sym.location;
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! LSP SymbolKind constants
    const LspSymbolKind = {
        "Class": 5,
        "Method": 6,
        "Property": 7,
        "Function": 12,
        "Variable": 13,
        "Constant": 14,
        "Namespace": 3,
        "Enum": 10,
        "Interface": 11,
        "Constructor": 9,
    };

    #! "textDocument/codeLens" method handler
    /** Provides code lens items showing reference counts above declarations.
        @param request LSP request with params: textDocument
        @return JSON-RPC response with CodeLens[]
    */
    private *string meth_td_codeLens(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            log(2, "'textDocument/codeLens' request for ignored URI '%s'", uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *list<auto> symbols = doc.findSymbols(True, True);
        if (!symbols) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # Filter to top-level declarations
        list<auto> result = ();
        foreach hash<auto> sym in (symbols) {
            if (sym.kind == ASTSymbolKind.Class
                    || sym.kind == ASTSymbolKind.Function
                    || sym.kind == ASTSymbolKind.Constant
                    || sym.kind == ASTSymbolKind.Namespace
                    || sym.kind == ASTSymbolKind.Interface
                    || sym.kind == ASTSymbolKind.Enum) {
                result += {
                    "range": sym.location.range,
                    "data": {
                        "uri": uri,
                        "name": sym.name,
                        "kind": sym.kind,
                        # the references of the symbol are found from its name
                        "position": doc.getNamePosition(sym.name, sym.location.range),
                    },
                };
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "codeLens/resolve" method handler
    /** Resolves a code lens item by counting references.
        @param request LSP request with params: the CodeLens to resolve
        @return JSON-RPC response with resolved CodeLens
    */
    private *string meth_codeLens_resolve(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> lens = request.params;
        if (!lens.data || !lens.data.uri) {
            return make_jsonrpc_response(jsonRpcVer, request.id, lens);
        }

        string uri = lens.data.uri;
        if (!exists documents{uri}) {
            lens.command = {"title": "0 references", "command": ""};
            return make_jsonrpc_response(jsonRpcVer, request.id, lens);
        }

        # count the references like textDocument/references, so the title matches the references shown
        Document doc = documents{uri};
        *list<auto> refs = findReferencesCrossDoc(doc, lens.data.position, False);
        if (!exists refs) {
            refs = doc.findReferences(lens.data.position, False);
        }
        int refCount = refs ? refs.size() : 0;

        lens.command = {
            "title": sprintf("%d reference%s", refCount, refCount == 1 ? "" : "s"),
            "command": "qls.showReferences",
            "arguments": (uri, lens.data.position),
        };

        return make_jsonrpc_response(jsonRpcVer, request.id, lens);
    }

    #! "textDocument/prepareTypeHierarchy" method handler
    /** Finds the class at the given position and returns a TypeHierarchyItem.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with TypeHierarchyItem[] or null
    */
    private *string meth_td_prepareTypeHierarchy(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        Document doc = documents{uri};
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo || symbolInfo.kind != ASTSymbolKind.Class) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        list<auto> result = ({
            "name": symbolInfo.name,
            "kind": LspSymbolKind.Class,
            "uri": uri,
            "range": symbolInfo.range,
            "selectionRange": symbolInfo.range,
        },);

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "typeHierarchy/supertypes" method handler
    /** Finds the parent classes of the given TypeHierarchyItem.
        @param request LSP request with params: TypeHierarchyItem
        @return JSON-RPC response with TypeHierarchyItem[]
    */
    private *string meth_typeHierarchy_supertypes(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> item = request.params.item ?? request.params;

        if (!item.name || !item.uri || !item.range || !item.range.start) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        string uri = item.uri;
        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *list<string> superNames = doc.getSuperclassNames(item.range.start);
        if (!superNames) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # Resolve each superclass to its declaration
        list<auto> result = ();
        foreach string parentName in (superNames) {
            # Search parsed/open docs first; defer standard module parsing until needed.
            list<auto> symbols = findWorkspaceSymbols(parentName, True);

            bool found = False;
            foreach hash<auto> sym in (symbols) {
                if (sym.kind == ASTSymbolKind.Class) {
                    result += {
                        "name": sym.name,
                        "kind": LspSymbolKind.Class,
                        "uri": sym.location.uri,
                        "range": sym.location.range,
                        "selectionRange": sym.location.range,
                    };
                    found = True;
                    break;  # take first match
                }
            }
            if (found) {
                continue;
            }

            symbols = findStdModuleSymbols(parentName, "typeHierarchy/supertypes: " + parentName);
            foreach hash<auto> sym in (symbols) {
                if (sym.kind == ASTSymbolKind.Class) {
                    result += {
                        "name": sym.name,
                        "kind": LspSymbolKind.Class,
                        "uri": sym.location.uri,
                        "range": sym.location.range,
                        "selectionRange": sym.location.range,
                    };
                    break;  # take first match
                }
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! Resolves the canonical qualified class name for a TypeHierarchyItem or class position
    private:internal *string resolveCanonicalClassName(*string uri, *hash<auto> pos, string bareOrQualName,
            hash<ClassGraph> graph) {
        if (uri.val()) {
            *FileIndex idx = exists documents{uri}
                ? documents{uri}.getIndex()
                : (workspaceIndex{uri} ?? stdModuleIndex{uri});
            if (idx) {
                list<hash<IndexedClass>> clist = idx.getClasses();
                if (pos) {
                    foreach hash<IndexedClass> cls in (clist) {
                        hash<auto> r = idx.getSymbol(cls.symbol).location.range;
                        if (r.start.line == pos.line && r.start.character == pos.character) {
                            return cls.qualifiedName;
                        }
                    }
                }
                foreach hash<IndexedClass> cls in (clist) {
                    if (cls.qualifiedName == bareOrQualName || cls.name == bareOrQualName) {
                        return cls.qualifiedName;
                    }
                }
            }
        }
        string clean = (bareOrQualName.size() >= 2 && bareOrQualName.substr(0, 2) == "::")
            ? bareOrQualName.substr(2) : bareOrQualName;
        if (exists graph.qualifiedParents{clean}) {
            return clean;
        }
        if (graph.classesByBareName{clean} && graph.classesByBareName{clean}.size() == 1) {
            return (keys graph.classesByBareName{clean})[0];
        }
        return NOTHING;
    }

    #! "typeHierarchy/subtypes" method handler
    /** Finds DIRECT subclasses that extend the given TypeHierarchyItem (LSP returns one level at a time).
        @param request LSP request with params: TypeHierarchyItem
        @return JSON-RPC response with TypeHierarchyItem[]
    */
    private *string meth_typeHierarchy_subtypes(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> item = request.params.item ?? request.params;

        if (!item.name) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        string targetName = item.name;
        *hash<auto> itemPos = item.selectionRange.start ?? item.range.start;

        code<list<auto>(bool)> collectDirectSubtypes = list<auto> sub (bool includeStd) {
            hash<ClassGraph> graph = getCombinedClassGraph(includeStd);
            *string targetQual = resolveCanonicalClassName(item.uri, itemPos, targetName, graph);
            if (!targetQual) {
                return ();
            }
            *hash<string, bool> directChildren = graph.qualifiedChildren{targetQual};
            if (!directChildren) {
                return ();
            }
            list<auto> out = ();
            hash<string, bool> seen = {};
            foreach FileIndex index in (getAllIndexes(includeStd)) {
                checkCancelled();
                foreach hash<IndexedClass> cls in (index.getClasses()) {
                    if (directChildren{cls.qualifiedName} && !seen{cls.qualifiedName + "|" + index.getUri()}) {
                        seen{cls.qualifiedName + "|" + index.getUri()} = True;
                        hash<auto> range = index.getSymbol(cls.symbol).location.range;
                        out += {
                            "name": cls.name,
                            "kind": LspSymbolKind.Class,
                            "uri": index.getUri(),
                            "range": range,
                            "selectionRange": range,
                        };
                    }
                }
            }
            return out;
        };

        list<auto> result = collectDirectSubtypes(False);
        if (result.empty()) {
            if (backgroundIndexing && !stdModuleIndexLoaded) {
                # Check partially indexed standard modules without blocking for full indexing
                foreach FileIndex index in (stdIndexPartial.iterator()) {
                    checkCancelled();
                    foreach hash<IndexedClass> cls in (index.getClasses()) {
                        foreach string p in (cls.parents) {
                            if (p == targetName || FileIndex::getLastComponent(p) == targetName) {
                                hash<auto> range = index.getSymbol(cls.symbol).location.range;
                                result += {
                                    "name": cls.name,
                                    "kind": LspSymbolKind.Class,
                                    "uri": index.getUri(),
                                    "range": range,
                                    "selectionRange": range,
                                };
                                break;
                            }
                        }
                    }
                }
            } else {
                ensureStdModuleIndex("typeHierarchy/subtypes: " + targetName);
                result = collectDirectSubtypes(True);
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! Node types that should not be renamed
    const NonRenameableTypes = {
        "parse_directive": True,
        "string_literal": True,
        "number_literal": True,
        "regex_literal": True,
        "line_comment": True,
        "block_comment": True,
    };

    #! "textDocument/prepareRename" method handler
    /** Checks if the symbol at position can be renamed and returns its range.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with {range, placeholder} or null
    */
    private *string meth_td_prepareRename(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        Document doc = documents{uri};
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo || !symbolInfo.name) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        # Reject rename on non-renameable constructs (strings, comments, etc.)
        *list<auto> nodes = doc.getNodesInfo();
        if (nodes) {
            *string nodeType = findNodeTypeAtPosition(nodes, request.params.position);
            if (nodeType && NonRenameableTypes{nodeType}) {
                return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
            }
        }

        *hash<auto> scopeInfo = doc.getReferenceScope(request.params.position);
        if (scopeInfo && (scopeInfo.is_untyped_receiver || scopeInfo.is_ambiguous)) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }
        if (scopeInfo && scopeInfo.name && scopeInfo.scope != "local" && !scopeInfo.is_hash_key) {
            bool inStd = exists stdModuleIndex{uri} || (stdModuleIndexLoaded && (doc.getLoadInfo().requiredModules || doc.getLoadInfo().requiredUris));
            if (scopeInfo.kind == "member" && scopeInfo.owner && scopeInfo.owner_unresolved) {
                hash<ClassGraph> graph = getCombinedClassGraph(inStd);
                *list<string> ambigCands;
                FileIndex::resolveQualifiedName(scopeInfo.owner_ns ?? "",
                    scopeInfo.owner_leading_colons ?? False, scopeInfo.owner,
                    graph.qualifiedParents, graph.classesByBareName, \ambigCands);
                if (ambigCands) {
                    return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
                }
            } else if (scopeInfo.kind == "unresolved") {
                if (scopeInfo.qualifier) {
                    hash<ClassGraph> graph = getCombinedClassGraph(inStd);
                    *list<string> ambigCands;
                    FileIndex::resolveQualifiedName(scopeInfo.enclosing_ns ?? "",
                        scopeInfo.qualifier_leading_colons ?? False, scopeInfo.qualifier,
                        graph.qualifiedParents, graph.classesByBareName, \ambigCands);
                    if (ambigCands) {
                        return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
                    }
                } else {
                    list<string> decls = collectKnownTopLevelDecls(scopeInfo.name, inStd);
                    if (decls.size() > 1) {
                        hash<string, bool> declSet = (map {$1: True}, decls) ?? {};
                        hash<string, hash<string, bool>> byBare = {};
                        foreach string d in (decls) {
                            byBare{FileIndex::getLastComponent(d)}{d} = True;
                        }
                        *list<string> ambigCands;
                        FileIndex::resolveQualifiedName(scopeInfo.enclosing_ns ?? "", False,
                            scopeInfo.name, declSet, byBare, \ambigCands);
                        if (ambigCands) {
                            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
                        }
                    }
                }
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, {
            "range": symbolInfo.range,
            "placeholder": symbolInfo.name,
        });
    }

    #! "textDocument/rename" method handler
    /** Renames a symbol across all open documents.
        @param request LSP request with params: textDocument, position, newName
        @return JSON-RPC response with WorkspaceEdit
    */
    private *string meth_td_rename(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::renameParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;
        string newName = request.params.newName;

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        Document doc = documents{uri};

        # Get all references (include declaration) via cross-doc search in strict rename mode
        *hash<auto> skippedUntyped;
        *hash<auto> searchStatus;
        *list<auto> refs = findReferencesCrossDoc(doc, request.params.position, True, NOTHING,
            \skippedUntyped, True, True, \searchStatus);
        if (searchStatus.origin_untyped) {
            string symName = QLSServer::getIdentifierAt(doc, request.params.position) ?? "";
            return ErrorResponse::invalidParams(request,
                sprintf("Cannot rename member %y: receiver has an untyped or unknown type", symName));
        }
        if (searchStatus.origin_ambiguous) {
            string symName = QLSServer::getIdentifierAt(doc, request.params.position) ?? "";
            string detail = searchStatus.ambiguous_candidates
                ? sprintf(" (%s)", join(", ", searchStatus.ambiguous_candidates)) : "";
            return ErrorResponse::invalidParams(request,
                sprintf("Cannot rename %y: symbol is ambiguous across multiple namespaces%s", symName, detail));
        }
        if (!refs) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        code<string(hash<auto>)> formatSkippedFiles = string sub (hash<auto> skMap) {
            list<string> fileNames = ();
            foreach string skUri in (sort(keys skMap)) {
                string fname = skUri;
                try { fname = basename(Document::getFilePath(skUri)); } catch () {}
                push fileNames, sprintf("%s (%d)", fname, skMap{skUri});
            }
            if (fileNames.size() > 5) {
                fileNames = fileNames[0..4] + (sprintf("and %d more", fileNames.size() - 5),);
            }
            return join(", ", fileNames);
        };

        if (skippedUntyped) {
            int totalSkipped = 0;
            map totalSkipped += $1, skippedUntyped.iterator();
            string symName = QLSServer::getIdentifierAt(doc, request.params.position) ?? "";
            push messagesToSend, Notification::showMessage(jsonRpcVer, MessageType.Warning,
                sprintf("Rename of %y skipped %d occurrence(s) on untyped receiver(s) in %d file(s): %s",
                    symName, totalSkipped, skippedUntyped.size(), formatSkippedFiles(skippedUntyped)));
        }
        if (searchStatus.skipped_ambiguous) {
            int totalAmbig = 0;
            map totalAmbig += $1, searchStatus.skipped_ambiguous.iterator();
            string symName = QLSServer::getIdentifierAt(doc, request.params.position) ?? "";
            push messagesToSend, Notification::showMessage(jsonRpcVer, MessageType.Warning,
                sprintf("Rename of %y skipped %d ambiguous occurrence(s) in %d file(s): %s",
                    symName, totalAmbig, searchStatus.skipped_ambiguous.size(),
                    formatSkippedFiles(searchStatus.skipped_ambiguous)));
        }

        # Group edits by URI
        hash<auto> changes;
        foreach hash<auto> ref in (refs) {
            string refUri = ref.uri;
            if (!changes{refUri}) {
                changes{refUri} = ();
            }
            push changes{refUri}, {
                "range": ref.range,
                "newText": newName,
            };
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, {
            "changes": changes,
        });
    }

    #! "textDocument/implementation" method handler
    /** For abstract methods, finds concrete implementations in subclasses.
        For classes, finds subclasses. For concrete methods, returns the definition itself.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with Location[]
    */
    private *string meth_td_implementation(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        list<auto> result = ();

        # Collect transitive descendants of a canonical class with cycle protection
        code<hash<string, bool>(string, hash<ClassGraph>)> getDescendants = hash<string, bool> sub (
                string rootQual, hash<ClassGraph> graph) {
            hash<string, bool> visited = {rootQual: True};
            hash<string, bool> desc = {};
            list<string> q = (rootQual,);
            for (int qi = 0; qi < q.size(); ++qi) {
                checkCancelled();
                foreach string ch in (keys graph.qualifiedChildren{q[qi]}) {
                    if (!visited{ch}) {
                        visited{ch} = True;
                        desc{ch} = True;
                        push q, ch;
                    }
                }
            }
            return desc;
        };

        if (symbolInfo.kind == ASTSymbolKind.Class) {
            hash<ClassGraph> graph = getCombinedClassGraph(stdModuleIndexLoaded);
            *string targetQual = resolveCanonicalClassName(uri, symbolInfo.range.start, symbolInfo.name, graph);
            if (targetQual) {
                hash<string, bool> descendants = getDescendants(targetQual, graph);
                if (descendants) {
                    foreach FileIndex index in (getAllIndexes()) {
                        checkCancelled();
                        foreach hash<IndexedClass> cls in (index.getClasses()) {
                            if (descendants{cls.qualifiedName}) {
                                result += index.getSymbol(cls.symbol).location;
                            }
                        }
                    }
                }
            }
        } else if (symbolInfo.kind == ASTSymbolKind.Method
                || symbolInfo.kind == ASTSymbolKind.Function) {
            # For methods: find implementations across all transitive subclasses of the enclosing class
            *hash<auto> scopeInfo = doc.getReferenceScope(request.params.position);
            *string enclosingQual = scopeInfo.owner ?? scopeInfo.enclosing_class;
            hash<ClassGraph> graph = getCombinedClassGraph(stdModuleIndexLoaded);
            if (!enclosingQual) {
                *list<auto> scopeSyms = doc.findScopeSymbolsDetailed(request.params.position);
                if (scopeSyms) {
                    foreach hash<auto> sym in (scopeSyms) {
                        if (sym.kind == ASTSymbolKind.Class) {
                            enclosingQual = resolveCanonicalClassName(uri, sym.range.start, sym.name, graph);
                            break;
                        }
                    }
                }
            }

            if (enclosingQual) {
                string methodName = symbolInfo.name;
                hash<string, bool> descendants = getDescendants(enclosingQual, graph);
                if (descendants) {
                    foreach FileIndex index in (getAllIndexes()) {
                        checkCancelled();
                        list<string> matchingWithMember = index.getQualifiedClassesWithMember(methodName);
                        if (!matchingWithMember) {
                            continue;
                        }
                        hash<string, bool> withMemSet = (map {$1: True}, matchingWithMember) ?? {};
                        foreach hash<IndexedClass> cls in (index.getClasses()) {
                            if (!descendants{cls.qualifiedName} || !withMemSet{cls.qualifiedName}) {
                                continue;
                            }
                            # Match by canonical qualified class name so two namespaces in the same file
                            # declaring classes with the same bare name never collide
                            string qualMember = cls.qualifiedName + "::" + methodName;
                            list<hash<auto>> syms = index.findMatchingSymbols(qualMember, True);
                            if (!syms) {
                                syms = index.findMatchingSymbols("::" + qualMember, True);
                            }
                            foreach hash<auto> sym in (syms) {
                                if (sym.kind == ASTSymbolKind.Method
                                        || sym.kind == ASTSymbolKind.Function) {
                                    result += sym.location;
                                    break;
                                }
                            }
                        }
                    }
                }
            }

            # If no implementations found and this isn't abstract, return the definition itself
            if (result.empty()) {
                *list<auto> defs = doc.resolveDefinition(request.params.position);
                if (defs) {
                    result = defs;
                } else {
                    result += {"uri": uri, "range": symbolInfo.range};
                }
            }
        } else {
            # For other symbols, return the definition
            *list<auto> defs = doc.resolveDefinition(request.params.position);
            if (defs) {
                result = defs;
            }
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "textDocument/inlayHint" method handler
    /** Shows parameter name hints at function/method call sites.
        @param request LSP request with params: textDocument, range
        @return JSON-RPC response with InlayHint[]
    */
    private *string meth_td_inlayHint(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (!request.params.range || !request.params.range.start || !request.params.range.end) {
            return ErrorResponse::invalidParams(request,
                "required attribute 'range' with 'start' and 'end' is missing");
        }

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};

        # Get the requested range
        int startLine = request.params.range.start.line;
        int endLine = request.params.range.end.line;

        # Walk the CST to find call_expression and new_expression nodes in range
        *list<auto> nodes = doc.getNodesInfo();
        if (!nodes) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        list<auto> hints = ();
        findCallHints(doc, nodes, startLine, endLine, \hints);

        return make_jsonrpc_response(jsonRpcVer, request.id, hints);
    }

    #! Recursively find call expressions and generate inlay hints
    private findCallHints(Document doc, list<auto> nodes, int startLine, int endLine,
            reference<list<auto>> hints) {
        foreach hash<auto> node in (nodes) {
            # Skip nodes outside the range
            if (node.loc.end_line < startLine || node.loc.start_line > endLine) {
                continue;
            }

            if (node.type == "call_expression" || node.type == "new_expression") {
                addHintsForCall(doc, node, \hints);
            }

            # Recurse into children
            if (node.children) {
                findCallHints(doc, node.children, startLine, endLine, \hints);
            }
        }
    }

    #! Add parameter name hints for a call expression
    private addHintsForCall(Document doc, hash<auto> callNode,
            reference<list<auto>> hints) {
        # Find the argument list
        *list<auto> children = callNode.children;
        if (!children) {
            return;
        }

        # Find the function/method name and argument_list
        *string funcName;
        *hash<auto> argListNode;
        *string targetType;

        foreach hash<auto> child in (children) {
            if (child.type == "argument_list") {
                argListNode = child;
            } else if (child.type == "identifier") {
                funcName = child.text;
            } else if (child.type == "scoped_identifier") {
                funcName = child.text;
            } else if (child.type == "member_expression") {
                # obj.method — get the method name
                if (child.children) {
                    foreach hash<auto> mc in (child.children) {
                        if (mc.type == "identifier") {
                            funcName = mc.text;
                        }
                    }
                }
            } else if (child.type == "simple_type" || child.type == "scoped_type") {
                # new ClassName(...) — the class name
                funcName = "constructor";
                targetType = child.text;
            }
        }

        if (!argListNode || !argListNode.children) {
            return;
        }

        # Collect actual argument nodes (skip commas and parens)
        list<hash<auto>> args = ();
        foreach hash<auto> argChild in (argListNode.children) {
            if (argChild.type != "," && argChild.type != "(" && argChild.type != ")") {
                args += argChild;
            }
        }

        # Skip single-argument calls (too noisy)
        if (args.size() <= 1) {
            return;
        }

        # Look up the function/method to get parameter names
        *list<hash<auto>> params;

        if (targetType) {
            # Constructor call
            *list<auto> members = doc.findTypeMembers(targetType, True);
            if (members) {
                foreach hash<auto> sym in (members) {
                    if (sym.name == "constructor" && sym.params) {
                        params = sym.params;
                        break;
                    }
                }
            }
        } else if (funcName) {
            # Try scope symbols first
            *list<auto> scopeSyms = doc.findScopeSymbolsDetailed({
                "line": callNode.loc.start_line,
                "character": callNode.loc.start_column,
            });
            if (scopeSyms) {
                foreach hash<auto> sym in (scopeSyms) {
                    if (sym.name == funcName && sym.params) {
                        params = sym.params;
                        break;
                    }
                }
            }
        }

        if (!params) {
            return;
        }

        # Add hints for each argument that we have a param name for
        for (int i = 0; i < args.size() && i < params.size(); i++) {
            string paramName = params[i].name;
            # Skip if the argument text already matches the param name
            if (args[i].text == paramName) {
                continue;
            }
            hints += {
                "position": {
                    "line": args[i].loc.start_line,
                    "character": args[i].loc.start_column,
                },
                "label": paramName + ":",
                "kind": 2,  # InlayHintKind.Parameter
                "paddingRight": True,
            };
        }
    }

    #! "textDocument/prepareCallHierarchy" method handler
    /** Validates the position is on a callable and returns a CallHierarchyItem.
        @param request LSP request with params: textDocument, position
        @return JSON-RPC response with CallHierarchyItem[] or null
    */
    private *string meth_td_prepareCallHierarchy(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        Document doc = documents{uri};
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        # Only allow callables
        if (symbolInfo.kind != ASTSymbolKind.Function
                && symbolInfo.kind != ASTSymbolKind.Method
                && symbolInfo.kind != ASTSymbolKind.Constructor) {
            return make_jsonrpc_response(jsonRpcVer, request.id, NOTHING);
        }

        int lspKind;
        switch (symbolInfo.kind) {
            case ASTSymbolKind.Function:
                lspKind = LspSymbolKind.Function;
                break;
            case ASTSymbolKind.Method:
                lspKind = LspSymbolKind.Method;
                break;
            case ASTSymbolKind.Constructor:
                lspKind = LspSymbolKind.Constructor;
                break;
            default:
                lspKind = LspSymbolKind.Function;
                break;
        }

        list<auto> result = ({
            "name": symbolInfo.name,
            "kind": lspKind,
            "uri": uri,
            "range": symbolInfo.range,
            "selectionRange": symbolInfo.range,
        },);

        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "callHierarchy/incomingCalls" method handler
    /** Finds callers of the given function/method.
        @param request LSP request with params: item (CallHierarchyItem)
        @return JSON-RPC response with CallHierarchyIncomingCall[]
    */
    private *string meth_callHierarchy_incomingCalls(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> item = request.params.item ?? request.params;
        if (!item.name || !item.uri || !item.range || !item.range.start) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        string uri = item.uri;
        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};

        # Find all references to this function across docs
        hash<string, Document> searchedDocs = {};
        *list<auto> refs = findReferencesCrossDoc(doc, item.range.start, False, \searchedDocs);
        if (!exists refs) {
            refs = doc.findReferences(item.range.start, False);
        }
        if (!refs) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # For each reference, find the enclosing function/method
        # Group by enclosing function
        hash<string, hash<auto>> callers;
        foreach hash<auto> ref in (refs) {
            string refUri = ref.uri;
            *Document refDoc = documents{refUri} ?? searchedDocs{refUri} ?? getIndexedDocument(refUri);
            if (!refDoc) {
                continue;
            }

            # Find the enclosing callable by checking which function's range
            # contains the reference position
            int refLine = ref.range.start.line;
            *list<auto> scopeSyms = refDoc.findScopeSymbolsDetailed(ref.range.start);
            *hash<auto> enclosing;
            if (scopeSyms) {
                foreach hash<auto> sym in (scopeSyms) {
                    if (sym.kind == ASTSymbolKind.Function
                            || sym.kind == ASTSymbolKind.Method
                            || sym.kind == ASTSymbolKind.Constructor) {
                        # Check if this function's range contains the reference
                        hash<auto> r = sym.location.range;
                        if (r.start.line <= refLine && r.end.line >= refLine) {
                            enclosing = sym;
                            break;
                        }
                    }
                }
            }

            if (enclosing) {
                string key = refUri + ":" + enclosing.name + ":" + string(enclosing.location.range.start.line);
                if (!callers{key}) {
                    int callerKind;
                    switch (enclosing.kind) {
                        case ASTSymbolKind.Function: callerKind = LspSymbolKind.Function; break;
                        case ASTSymbolKind.Method: callerKind = LspSymbolKind.Method; break;
                        case ASTSymbolKind.Constructor: callerKind = LspSymbolKind.Constructor; break;
                        default: callerKind = LspSymbolKind.Function; break;
                    }
                    callers{key} = {
                        "from": {
                            "name": enclosing.name,
                            "kind": callerKind,
                            "uri": refUri,
                            "range": enclosing.location.range,
                            "selectionRange": enclosing.location.range,
                        },
                        "fromRanges": (),
                    };
                }
                push callers{key}.fromRanges, ref.range;
            }
        }

        list<auto> result = callers.values();
        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! "callHierarchy/outgoingCalls" method handler
    /** Finds functions/methods called from the given function/method.
        @param request LSP request with params: item (CallHierarchyItem)
        @return JSON-RPC response with CallHierarchyOutgoingCall[]
    */
    private *string meth_callHierarchy_outgoingCalls(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }

        hash<auto> item = request.params.item ?? request.params;
        if (!item.name || !item.uri || !item.range || !item.range.start || !item.range.end) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        string uri = item.uri;
        if (!exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};

        # Walk the function body for call_expression nodes
        *list<auto> nodes = doc.getNodesInfo();
        if (!nodes) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        int funcStartLine = item.range.start.line;
        int funcEndLine = item.range.end.line;

        # Find call targets within the function body
        list<hash<auto>> callTargets = ();
        findCallTargets(nodes, funcStartLine, funcEndLine, \callTargets);

        # Resolve each call target to its definition
        hash<string, hash<auto>> outgoing;
        foreach hash<auto> target in (callTargets) {
            # Try to resolve the definition
            *list<auto> defs = doc.resolveDefinition(target.position);
            if (!defs) {
                defs = resolveDefinitionCrossDoc(doc, target.position);
            }

            if (defs && defs.size() > 0) {
                hash<auto> def = defs[0];
                string key = def.uri + ":" + target.name + ":" + string(def.range.start.line);
                if (!outgoing{key}) {
                    # Resolve the target's symbol kind
                    int targetKind = LspSymbolKind.Function;
                    *Document targetDoc = getAnyDocument(def.uri);
                    if (targetDoc) {
                        *hash<auto> targetInfo = targetDoc.findSymbolInfo(def.range.start);
                        if (targetInfo) {
                            switch (targetInfo.kind) {
                                case ASTSymbolKind.Method:
                                    targetKind = LspSymbolKind.Method;
                                    break;
                                case ASTSymbolKind.Constructor:
                                    targetKind = LspSymbolKind.Constructor;
                                    break;
                            }
                        }
                    }
                    outgoing{key} = {
                        "to": {
                            "name": target.name,
                            "kind": targetKind,
                            "uri": def.uri,
                            "range": def.range,
                            "selectionRange": def.range,
                        },
                        "fromRanges": (),
                    };
                }
                push outgoing{key}.fromRanges, target.range;
            }
        }

        list<auto> result = outgoing.values();
        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }

    #! Find call target names and positions within a function body
    private findCallTargets(list<auto> nodes, int startLine, int endLine,
            reference<list<hash<auto>>> targets) {
        foreach hash<auto> node in (nodes) {
            if (node.loc.end_line < startLine || node.loc.start_line > endLine) {
                continue;
            }

            if (node.type == "call_expression") {
                # Extract the function name from the call
                *string name;
                *hash<auto> nameNode;
                if (node.children) {
                    foreach hash<auto> child in (node.children) {
                        if (child.type == "identifier") {
                            name = child.text;
                            nameNode = child;
                            break;
                        } else if (child.type == "member_expression") {
                            # obj.method — get the method name
                            if (child.children) {
                                foreach hash<auto> mc in (child.children) {
                                    if (mc.type == "identifier") {
                                        name = mc.text;
                                        nameNode = mc;
                                    }
                                }
                            }
                            break;
                        }
                    }
                }
                if (name && nameNode) {
                    targets += {
                        "name": name,
                        "position": {
                            "line": nameNode.loc.start_line,
                            "character": nameNode.loc.start_column,
                        },
                        "range": {
                            "start": {
                                "line": nameNode.loc.start_line,
                                "character": nameNode.loc.start_column,
                            },
                            "end": {
                                "line": nameNode.loc.end_line,
                                "character": nameNode.loc.end_column,
                            },
                        },
                    };
                }
            }

            if (node.children) {
                findCallTargets(node.children, startLine, endLine, \targets);
            }
        }
    }

    #! "textDocument/semanticTokens/full" method handler
    /** Returns all semantic tokens for the entire document.
        @param request LSP request with params: textDocument
        @return JSON-RPC response with {data: [deltaLine, deltaStartChar, length, tokenType, tokenModifiers, ...]}
    */
    private *string meth_td_semanticTokensFull(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {"data": ()});
        }

        Document doc = documents{uri};
        list<int> data = encodeSemanticTokens(doc.semanticTokens());
        return make_jsonrpc_response(jsonRpcVer, request.id, storeSemanticTokens(uri, data));
    }

    #! Stores the semantic tokens returned for a document, for later delta requests
    /** @param uri the document URI
        @param data the encoded semantic tokens for the document

        @return an LSP \c SemanticTokens hash with \c resultId and \c data keys
    */
    private:internal hash<auto> storeSemanticTokens(string uri, list<int> data) {
        hash<auto> result = {"resultId": string(++semanticTokensResultCount), "data": data};
        semanticTokensResults{uri} = result;
        return result;
    }

    #! "textDocument/semanticTokens/full/delta" method handler
    /** Returns the changes to the semantic tokens since the result with the given ID, or all tokens if that result
        is not the last one returned for the document.
    */
    private *string meth_td_semanticTokensDelta(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }
        string uri = request.params.textDocument.uri;
        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {"data": ()});
        }
        list<int> data = encodeSemanticTokens(documents{uri}.semanticTokens());
        *hash<auto> previous = semanticTokensResults{uri};
        if (!previous || previous.resultId != request.params.previousResultId) {
            return make_jsonrpc_response(jsonRpcVer, request.id, storeSemanticTokens(uri, data));
        }
        list<hash<auto>> edits = QLSServer::getSemanticTokensEdits(previous.data, data);
        hash<auto> result = storeSemanticTokens(uri, data);
        return make_jsonrpc_response(jsonRpcVer, request.id, {"resultId": result.resultId, "edits": edits});
    }

    #! Returns the LSP \c SemanticTokensEdit list that changes the old token data to the new data
    /** The data between the common prefix and the common suffix is replaced by one edit.

        @param oldData the old token data
        @param newData the new token data

        @return an empty list if the data is the same, otherwise one edit
    */
    static list<hash<auto>> getSemanticTokensEdits(list<int> oldData, list<int> newData) {
        int prefix = 0;
        while (prefix < oldData.size() && prefix < newData.size() && oldData[prefix] == newData[prefix]) {
            ++prefix;
        }
        if (prefix == oldData.size() && prefix == newData.size()) {
            return ();
        }
        int suffix = 0;
        while (suffix < oldData.size() - prefix && suffix < newData.size() - prefix
                && oldData[oldData.size() - 1 - suffix] == newData[newData.size() - 1 - suffix]) {
            ++suffix;
        }
        int end = newData.size() - suffix;
        return ({
            "start": prefix,
            "deleteCount": oldData.size() - prefix - suffix,
            "data": end > prefix ? newData[prefix..end - 1] : (),
        },);
    }

    #! "textDocument/semanticTokens/range" method handler
    /** Returns semantic tokens for a specified range.
        @param request LSP request with params: textDocument, range
        @return JSON-RPC response with {data: [deltaLine, deltaStartChar, length, tokenType, tokenModifiers, ...]}
    */
    private *string meth_td_semanticTokensRange(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (!request.params.range || !request.params.range.start || !request.params.range.end) {
            return ErrorResponse::invalidParams(request,
                "required attribute 'range' with 'start' and 'end' is missing");
        }

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, {"data": ()});
        }

        Document doc = documents{uri};

        int startLine = request.params.range.start.line;
        int endLine = request.params.range.end.line;
        *list<auto> tokens = doc.semanticTokens(startLine, endLine);

        list<int> data = encodeSemanticTokens(tokens);
        return make_jsonrpc_response(jsonRpcVer, request.id, {"data": data});
    }

    #! Delta-encode semantic tokens per LSP spec
    /** @param tokens list of {line, startChar, length, tokenType, tokenModifiers} hashes
        @return flat list of integers: [deltaLine, deltaStartChar, length, tokenType, tokenModifiers, ...]
    */
    private list<int> encodeSemanticTokens(*list<auto> tokens) {
        list<int> data = ();
        if (!tokens) {
            return data;
        }

        int prevLine = 0;
        int prevChar = 0;

        foreach hash<auto> t in (tokens) {
            int deltaLine = t.line - prevLine;
            int deltaChar = deltaLine == 0 ? t.startChar - prevChar : t.startChar;

            push data, deltaLine;
            push data, deltaChar;
            push data, t.length;
            push data, t.tokenType;
            push data, t.tokenModifiers;

            prevLine = t.line;
            prevChar = t.startChar;
        }

        return data;
    }

    #! "textDocument/codeAction" method handler
    /** Returns available code actions for the given range/context.
        @param request LSP request with params: textDocument, range, context
        @return JSON-RPC response with CodeAction[]
    */
    private *string meth_td_codeAction(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }

        string uri = request.params.textDocument.uri;

        if (ignoredUris{uri} || !exists documents{uri}) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        Document doc = documents{uri};
        *string text = doc.getText();
        if (!exists text) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        list<auto> actions = QLSServer::getQuickFixes(uri, request.params.context.diagnostics);

        # --- Sort imports ---
        *list<auto> sortAction = buildSortImportsAction(uri, text);
        if (sortAction) {
            push actions, sortAction[0];
        }

        # --- Add %modern ---
        *list<auto> modernAction = buildAddModernAction(uri, text);
        if (modernAction) {
            push actions, modernAction[0];
        }

        return make_jsonrpc_response(jsonRpcVer, request.id, actions);
    }

    #! "textDocument/documentLink" method handler
    /** Returns links for the files of the module and include directives of an open document.
    */
    private *string meth_td_documentLink(hash<auto> request) {
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentIdentifier(request, request.params);
        if (validation) {
            return validation;
        }
        string uri = request.params.textDocument.uri;
        if (ignoredUris{uri} || !exists documents{uri} || uri !~ /^file:\//) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }
        *string text = documents{uri}.getText();
        return make_jsonrpc_response(jsonRpcVer, request.id,
            text ? DocumentLinks::getLinks(Document::getFilePath(uri), text) : ());
    }

    #! Returns quick fix code actions for the fixes of Qore diagnostics
    /** @param uri the document URI
        @param diagnostics the diagnostics in the code action request; Qore diagnostics have their fixes in
        \c data

        @return the quick fix code actions; machine-applicable fixes are preferred
    */
    static list<hash<auto>> getQuickFixes(string uri, *list<auto> diagnostics) {
        list<hash<auto>> actions = ();
        string path = Document::getFilePath(uri);
        foreach auto diag in (diagnostics) {
            if (diag.typeCode() != NT_HASH || diag.data.fixes.typeCode() != NT_LIST) {
                continue;
            }
            foreach auto fix in (diag.data.fixes) {
                if (fix.typeCode() != NT_HASH || !fix.edits) {
                    continue;
                }
                # only edits in this document with known positions can be applied
                list<hash<auto>> edits = ();
                foreach auto edit in (fix.edits) {
                    if (edit.typeCode() != NT_HASH || (exists edit.file && edit.file != path)
                            || edit.startColumn < 0 || edit.endColumn < 0 || edit.startLine < 1) {
                        edits = ();
                        break;
                    }
                    push edits, {
                        "range": {
                            "start": {"line": edit.startLine - 1, "character": edit.startColumn},
                            "end": {"line": edit.endLine - 1, "character": edit.endColumn},
                        },
                        "newText": edit.replacement,
                    };
                }
                if (!edits) {
                    continue;
                }
                push actions, {
                    "title": fix.title,
                    "kind": "quickfix",
                    "diagnostics": (diag,),
                    "isPreferred": fix.applicability == "machine-applicable",
                    "edit": {"changes": {uri: edits}},
                };
            }
        }
        return actions;
    }

    #! Build a "Sort imports" code action if %requires directives are unsorted
    /** @param uri the URI to edit
        @param text the document text to check for out-of-order imports

        @return single-element list with the CodeAction, or NOTHING if already sorted
    */
    private *list<auto> buildSortImportsAction(string uri, string text) {
        # Extract %requires lines with their positions
        list<string> lines = text.split("\n");
        list<hash<auto>> requiresLines = ();

        for (int i = 0; i < lines.size(); i++) {
            if (lines[i] =~ /^%requires\s/) {
                push requiresLines, {"line": i, "text": lines[i]};
            }
        }

        if (requiresLines.size() < 2) {
            return NOTHING;
        }

        # Check if already sorted (case-insensitive by module name)
        list<string> moduleNames = map $1.text, requiresLines;
        list<string> sorted = sort(moduleNames, int sub (string l, string r) {
            return l.lwr() <=> r.lwr();
        });

        bool alreadySorted = True;
        for (int i = 0; i < moduleNames.size(); i++) {
            if (moduleNames[i] != sorted[i]) {
                alreadySorted = False;
                break;
            }
        }

        if (alreadySorted) {
            return NOTHING;
        }

        # Build text edits to reorder the lines
        list<auto> edits = ();
        for (int i = 0; i < requiresLines.size(); i++) {
            int lineNum = requiresLines[i].line;
            push edits, {
                "range": {
                    "start": {"line": lineNum, "character": 0},
                    "end": {"line": lineNum, "character": lines[lineNum].size()},
                },
                "newText": sorted[i],
            };
        }

        return ({
            "title": "Sort imports",
            "kind": "source.sortImports",
            "edit": {
                "changes": {
                    uri: edits,
                },
            },
        },);
    }

    #! Returns the code action that adds a %modern directive to a document that Qore does not parse in %modern mode
    /** Qore parses a file in %modern mode unless its name ends in \c ".q", so the action is offered only for such a
        document without a \c %modern directive (see isParsedModernByName()); the directive is added after a \c "#!"
        line, which must stay the first line of a script.

        @param uri the URI of the document
        @param text the text of the document

        @return a list with the code action, or NOTHING if the document is parsed in %modern mode
    */
    private *list<auto> buildAddModernAction(string uri, string text) {
        if (QLSServer::isParsedModernByName(uri) || text =~ /^%modern\b/m) {
            return NOTHING;
        }

        # the directive is added at the beginning of the file or after a "#!" line
        hash<auto> position = {"line": 0, "character": 0};
        string newText = "%modern\n";
        if (text.equalPartial("#!")) {
            int nl = text.find("\n");
            if (nl >= 0) {
                position.line = 1;
            } else {
                # the "#!" line is the only line and has no line end
                position.character = QLSServer::getUtf16Length(text);
                newText = "\n%modern\n";
            }
        }

        return ({
            "title": "Add %modern directive",
            "kind": "source",
            "edit": {
                "changes": {
                    uri: ({
                        "range": {
                            "start": position,
                            "end": position,
                        },
                        "newText": newText,
                    },),
                },
            },
        },);
    }

    #! Returns @ref True if Qore parses a source file in %modern mode by its name
    /** As the interpreter does, a file is parsed in %modern mode without a directive unless the name of the file ends
        in \c ".q" or the \c QORE_OLD_STYLE_DEFAULT environment variable is set to a value other than \c "0" (see
        @ref Qore::Program::applySourceDefaults() "Program::applySourceDefaults()").

        @param uri the URI or path of the file

        @return @ref True if the file is parsed in %modern mode without a directive

        @par Example:
        @code{.py}
# False
bool modern = QLSServer::isParsedModernByName("file:///home/user/legacy.q");
        @endcode
    */
    static bool isParsedModernByName(string uri) {
        *string oldStyle = getenv("QORE_OLD_STYLE_DEFAULT");
        if (oldStyle && oldStyle != "0") {
            return False;
        }
        # the extension of the last path component
        return !(uri =~ /\.q$/);
    }

    #! Returns the length of a string in UTF-16 code units, the unit of the characters of LSP positions
    private:internal static int getUtf16Length(string text) {
        int units = 0;
        for (int i = 0; i < text.length(); ++i) {
            units += text[i].getUnicode() > 0xffff ? 2 : 1;
        }
        return units;
    }

    #! Find the type of the most specific CST node at the given position
    /** @param nodes list from getNodesInfo()
        @param position {line, character}
        @return node type string, or NOTHING if not found
    */
    private *string findNodeTypeAtPosition(list<auto> nodes, hash<auto> position) {
        int line = position.line;
        int col = position.character;

        foreach hash<auto> node in (nodes) {
            if (node.loc.start_line <= line && node.loc.end_line >= line) {
                # Check children first for more specific match
                if (node.children) {
                    *string childType = findNodeTypeAtPosition(node.children, position);
                    if (childType) {
                        return childType;
                    }
                }
                # Check if position is within this node's column range on its line
                if (node.loc.start_line == node.loc.end_line) {
                    if (col >= node.loc.start_column && col < node.loc.end_column) {
                        return node.type;
                    }
                } else {
                    return node.type;
                }
            }
        }
        return NOTHING;
    }

    #! Returns the parsed document for an indexed file, or @ref nothing if the file is not indexed or cannot be parsed
    private:internal *Document getIndexedDocument(string uri) {
        *FileIndex index = workspaceIndex{uri} ?? stdModuleIndex{uri} ?? stdIndexPartial{uri};
        if (!index) {
            return NOTHING;
        }
        try {
            return treeCache.get(uri, index.getSourceSize());
        } catch (hash<ExceptionInfo> ex) {
            log(0, "WARNING: cannot parse %s: %s", uri, get_exception_string(ex));
        }
        return NOTHING;
    }

    #! Returns the open document or the parsed document of an indexed file for the given URI
    private:internal *Document getAnyDocument(string uri) {
        return documents{uri} ?? getIndexedDocument(uri);
    }

    #! Returns the symbol indexes searched for cross-document results, in search order
    /** Standard module indexes are only included if they have already been loaded.
    */
    private:internal list<hash<string, FileIndex>> getSearchIndexes() {
        list<hash<string, FileIndex>> ret = (workspaceIndex,);
        if (stdModuleIndexLoaded) {
            push ret, stdModuleIndex;
        }
        return ret;
    }

    #! Returns the identifier at the given position of an open document, or @ref nothing if there is none
    private:internal static *string getIdentifierAt(Document doc, hash<auto> position) {
        *string line = doc.getLine(position.line);
        if (!line) {
            return NOTHING;
        }
        int col = position.character;
        code<bool(int)> isWordChar = bool sub (int i) {
            return i >= 0 && i < line.size() && line[i] =~ /^[A-Za-z0-9_]$/;
        };
        if (!isWordChar(col)) {
            # the position may be just after the identifier
            if (!isWordChar(col - 1)) {
                return NOTHING;
            }
            --col;
        }
        int start = col;
        while (isWordChar(start - 1)) {
            --start;
        }
        int end = col;
        while (isWordChar(end + 1)) {
            ++end;
        }
        return line.substr(start, end - start + 1);
    }

    #! Returns the other open documents, keyed by URI
    private:internal hash<string, Document> getOtherOpenDocuments(string excludeUri) {
        hash<string, Document> ret = {};
        foreach hash<auto> i in (documents.pairIterator()) {
            if (i.key != excludeUri) {
                ret{i.key} = i.value;
            }
        }
        return ret;
    }

    #! Returns a hash of URI → AstTree for the given documents
    private:internal static hash<auto> getTrees(hash<string, Document> docs) {
        hash<auto> trees = {};
        foreach hash<auto> i in (docs.pairIterator()) {
            *astparser::AstTree tree = i.value.getTree();
            if (tree) {
                trees{i.key} = tree;
            }
        }
        return trees;
    }

    #! Adds the parsed document of an indexed file to a set of documents
    private:internal addIndexedDocument(reference<hash<string, Document>> docs, FileIndex index) {
        string uri = index.getUri();
        if (exists docs{uri}) {
            return;
        }
        *Document doc = getIndexedDocument(uri);
        if (doc) {
            docs{uri} = doc;
        }
    }

    #! Invalidates cached overlays that depend on open documents (didOpen / didChange / didClose)
    private:internal invalidateOpenDocCaches() {
        delete cachedUniverseLoadGraph;
        delete cachedUniverseLoadGraphWithStd;
        delete cachedCombinedClassGraph;
        delete cachedCombinedClassGraphWithStd;
        cachedReachableBySeed = {};
        cachedFwdByUri = {};
    }

    #! Invalidates cached indexed class graphs, load graphs, and decl maps whenever workspaceIndex or stdModuleIndex changes
    private:internal invalidateIndexCaches() {
        invalidateOpenDocCaches();
        delete indexedClassGraph;
        delete workspaceClassGraph;
        delete indexedLoadGraph;
        delete indexedLoadGraphWithStd;
        delete cachedWorkspaceDeclsByBare;
        delete cachedAllDeclsByBare;
    }

    #! Adds one file's load edges into a mutable load graph hash
    private:internal static addLoadGraphEdges(reference<hash<auto>> g, string u, hash<FileLoadInfo> li) {
        g.loadMap{u} = li;
        if (li.isModule && li.moduleName) {
            g.moduleFiles{li.moduleName}{u} = True;
            if (u =~ /\.qm$/) {
                g.dirToModule{dirname(u)} = li.moduleName;
            }
        }
        foreach string inc in (li.includeUris) {
            g.includeAdj{u}{inc} = True;
            g.includeAdj{inc}{u} = True;
        }
        foreach string rm in (li.requiredModules) {
            g.revReqMod{rm}{u} = True;
        }
        foreach string ru in (li.requiredUris) {
            g.revReqUri{ru}{u} = True;
        }
    }

    #! Removes one file's load edges from a mutable load graph hash
    private:internal static removeLoadGraphEdges(reference<hash<auto>> g, string u, hash<FileLoadInfo> li) {
        if (li.isModule && li.moduleName) {
            if (exists g.moduleFiles{li.moduleName}) {
                remove g.moduleFiles{li.moduleName}{u};
            }
            if (u =~ /\.qm$/ && g.dirToModule{dirname(u)} == li.moduleName) {
                remove g.dirToModule{dirname(u)};
            }
        }
        foreach string inc in (li.includeUris) {
            if (exists g.includeAdj{u}) {
                remove g.includeAdj{u}{inc};
            }
            if (exists g.includeAdj{inc}) {
                remove g.includeAdj{inc}{u};
            }
        }
        foreach string rm in (li.requiredModules) {
            if (exists g.revReqMod{rm}) {
                remove g.revReqMod{rm}{u};
            }
        }
        foreach string ru in (li.requiredUris) {
            if (exists g.revReqUri{ru}) {
                remove g.revReqUri{ru}{u};
            }
        }
    }

    #! Returns the cached indexed load graph (workspaceIndex, plus stdModuleIndex when includeStd is True)
    private:internal hash<auto> getIndexedLoadGraph(bool includeStd) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        if (wantStd && indexedLoadGraphWithStd) {
            return indexedLoadGraphWithStd;
        }
        if (!wantStd && indexedLoadGraph) {
            return indexedLoadGraph;
        }
        hash<auto> g = {
            "loadMap": {},
            "dirToModule": {},
            "includeAdj": {},
            "moduleFiles": {},
            "revReqMod": {},
            "revReqUri": {},
        };
        foreach hash<auto> i in (workspaceIndex.pairIterator()) {
            checkCancelled();
            QLSServer::addLoadGraphEdges(\g, i.key, i.value.getLoadInfo());
        }
        if (wantStd) {
            foreach hash<auto> i in (stdModuleIndex.pairIterator()) {
                checkCancelled();
                if (!exists g.loadMap{i.key}) {
                    QLSServer::addLoadGraphEdges(\g, i.key, i.value.getLoadInfo());
                }
            }
        }
        # Link split-module .qc siblings to their directory's .qm module
        if (g.dirToModule) {
            foreach hash<auto> i in (g.loadMap.pairIterator()) {
                checkCancelled();
                if (!i.value.isModule && i.key =~ /\.qc$/) {
                    *string mod = g.dirToModule{dirname(i.key)};
                    if (mod) {
                        hash<FileLoadInfo> updated = i.value;
                        updated.isModule = True;
                        updated.isLibrary = False;
                        updated.moduleName = mod;
                        g.loadMap{i.key} = updated;
                        g.moduleFiles{mod}{i.key} = True;
                    }
                }
            }
        }
        if (wantStd) {
            indexedLoadGraphWithStd = g;
        } else {
            indexedLoadGraph = g;
        }
        return g;
    }

    #! Returns the combined load graph overlaying live open documents on top of the cached indexed load graph
    private:internal hash<auto> getUniverseLoadGraph(bool includeStd) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        if (wantStd && cachedUniverseLoadGraphWithStd) {
            return cachedUniverseLoadGraphWithStd;
        }
        if (!wantStd && cachedUniverseLoadGraph) {
            return cachedUniverseLoadGraph;
        }
        hash<auto> g = getIndexedLoadGraph(includeStd);
        list<string> newQmDirs = ();
        foreach hash<auto> i in (documents.pairIterator()) {
            checkCancelled();
            string u = i.key;
            hash<FileLoadInfo> li = i.value.getLoadInfo();
            if (!li.isModule && u =~ /\.qc$/) {
                *string mod = g.dirToModule{dirname(u)};
                if (mod) {
                    li.isModule = True;
                    li.isLibrary = False;
                    li.moduleName = mod;
                }
            }
            *hash<FileLoadInfo> prev = g.loadMap{u};
            if (prev && prev == li) {
                continue;
            }
            if (prev) {
                QLSServer::removeLoadGraphEdges(\g, u, prev);
            }
            QLSServer::addLoadGraphEdges(\g, u, li);
            if (u =~ /\.qm$/ && ((prev && prev.moduleName != li.moduleName) || (li.isModule && li.moduleName))) {
                push newQmDirs, dirname(u);
            }
        }
        # If an open .qm changed/added/removed a module for a directory, update .qc siblings in that directory
        if (newQmDirs) {
            hash<string, bool> dirSet = (map {$1: True}, newQmDirs) ?? {};
            foreach hash<auto> i in (g.loadMap.pairIterator()) {
                checkCancelled();
                if (i.key =~ /\.qc$/) {
                    string d = dirname(i.key);
                    if (dirSet{d}) {
                        *string mod = g.dirToModule{d};
                        if (i.value.moduleName != mod) {
                            if (i.value.isModule && i.value.moduleName && exists g.moduleFiles{i.value.moduleName}) {
                                remove g.moduleFiles{i.value.moduleName}{i.key};
                            }
                            hash<FileLoadInfo> updated = i.value;
                            if (mod) {
                                updated.isModule = True;
                                updated.isLibrary = False;
                                updated.moduleName = mod;
                                g.moduleFiles{mod}{i.key} = True;
                            } else {
                                updated.isModule = False;
                                updated.isLibrary = True;
                                delete updated.moduleName;
                            }
                            g.loadMap{i.key} = updated;
                        }
                    }
                }
            }
        }
        # Precompute workspace library URIs so forward-seed BFS does not rescan loadMap per request
        hash<string, bool> libUris = {};
        foreach hash<auto> i in (g.loadMap.pairIterator()) {
            checkCancelled();
            if (i.value.isLibrary && !exists stdModuleIndex{i.key}) {
                libUris{i.key} = True;
            }
        }
        g.libraryUris = libUris;
        if (wantStd) {
            cachedUniverseLoadGraphWithStd = g;
        } else {
            cachedUniverseLoadGraph = g;
        }
        return g;
    }

    #! Returns candidate documents for a reference search
    /** @param doc the document containing the identifier
        @param position the LSP position of the identifier
        @param scopeInfo the reference scope, or @ref nothing to look up the scope at the position
        @param openVersions receives the versions recorded for open documents by URI
        @param searchedStd receives whether the search includes the standard module index

        @return a hash of candidate documents by URI, in search order
    */
    private:internal hash<string, Document> getReferenceCandidates(Document doc, hash<auto> position,
            *hash<auto> scopeInfo, *reference<hash<string, int>> openVersions,
            *reference<bool> searchedStd) {
        string uri = doc.getUri();
        int startVersion = doc.getVersion();
        hash<string, Document> ret = {};
        openVersions = {};
        searchedStd = False;

        *hash<auto> info = scopeInfo ?? doc.getReferenceScope(position);
        *string name = info.name ?? QLSServer::getIdentifierAt(doc, position);
        if (!name) {
            return ret;
        }
        # Callable-local variables/parameters and literal hash keys never need other files
        if (info && (info.is_hash_key || info.scope == "local")) {
            return ret;
        }

        # Determine whether stdModuleIndex could be relevant (origin is in stdModuleIndex, or
        # cursor is on an unresolved reference in a file that %requires external modules/files)
        bool inStd = exists stdModuleIndex{uri};
        bool needForwardSeed = info && (info.kind == "unresolved"
            || (info.kind == "member" && info.scope != "module")
            || (info.kind == "top_level" && info.enclosing_class));
        if (!inStd && stdModuleIndexLoaded && needForwardSeed) {
            hash<FileLoadInfo> docLi = doc.getLoadInfo();
            if (docLi.requiredModules || docLi.requiredUris) {
                inStd = True;
            }
        }

        hash<auto> lg = getUniverseLoadGraph(inStd);
        hash<auto> loadMap = lg.loadMap;
        hash<auto> includeAdj = lg.includeAdj;
        hash<auto> moduleFiles = lg.moduleFiles;
        hash<auto> revReqMod = lg.revReqMod;
        hash<auto> revReqUri = lg.revReqUri;

        # If the cursor is on an unresolved use (e.g. call to a library/module/included symbol),
        # seed only from declaring files actually visible forward from uri (never unrelated scripts).
        list<string> seedUris = (uri,);
        if (needForwardSeed) {
            list<string> fwdUris = getForwardReachableUriList(uri, inStd, lg);
            string seedSym = (info.kind == "member" && info.owner)
                ? FileIndex::getLastComponent(info.owner) : name;
            foreach string furi in (fwdUris) {
                checkCancelled();
                if (furi == uri) {
                    continue;
                }
                if (exists documents{furi}) {
                    if (documents{furi}.getTree()
                            && (documents{furi}.findMatchingSymbols(seedSym, True, True)
                                || (seedSym != name && documents{furi}.findMatchingSymbols(name, True, True)))) {
                        push seedUris, furi;
                    }
                } else {
                    *FileIndex idx = workspaceIndex{furi} ?? (inStd ? stdModuleIndex{furi} : NOTHING);
                    if (idx && (idx.declares(seedSym) || (seedSym != name && idx.declares(name)))) {
                        push seedUris, furi;
                    }
                }
            }
            # Only keep inStd if an actual std module file is in seedUris or uri is in stdModuleIndex
            if (!exists stdModuleIndex{uri}) {
                bool needStd = False;
                foreach string s in (seedUris) {
                    if (exists stdModuleIndex{s}) {
                        needStd = True;
                        break;
                    }
                }
                inStd = needStd;
            }
        }
        searchedStd = inStd;

        string reachKey = sprintf("%d|%d|%s|%s", inStd ? 1 : 0, (info && info.scope == "module") ? 1 : 0,
            uri, join("\n", sort(seedUris)));
        *hash<auto> cachedReach = cachedReachableBySeed{reachKey};
        if (!exists cachedReach) {
        # Step 1: Bidirectional %include connected component from seed URIs (design point #3)
        hash<string, bool> reachable = {};
        list<string> queue = ();
        foreach string s in (seedUris) {
            if (!reachable{s}) {
                reachable{s} = True;
                push queue, s;
            }
        }
        int qi = 0;
        while (qi < queue.size()) {
            checkCancelled();
            string cur = queue[qi++];
            foreach string nb in (keys includeAdj{cur}) {
                if (!reachable{nb} && exists loadMap{nb}) {
                    reachable{nb} = True;
                    push queue, nb;
                }
            }
        }

        # Step 2: Expand to same module, workspace libraries, and reverse %requires closure
        bool includeWorkspaceAll = False;
        hash<string, bool> targetModules = {};
        list<string> modQueue = ();
        list<string> uriQueue = ();
        foreach string u in (keys reachable) {
            checkCancelled();
            *hash<FileLoadInfo> li = loadMap{u};
            if (!li) {
                continue;
            }
            if (li.isModule && li.moduleName) {
                if (!targetModules{li.moduleName}) {
                    targetModules{li.moduleName} = True;
                    push modQueue, li.moduleName;
                }
                push uriQueue, u;
            } else if (li.isLibrary) {
                # Workspace .ql / standalone .qc library files share the workspace Program
                if (!exists stdModuleIndex{u}) {
                    includeWorkspaceAll = True;
                }
            }
        }

        # Add all files belonging to the same module(s) (design point #2: safe minimum for private:internal)
        foreach string m in (keys targetModules) {
            checkCancelled();
            foreach string f in (keys moduleFiles{m}) {
                if (!reachable{f}) {
                    reachable{f} = True;
                    push uriQueue, f;
                }
            }
        }

        # For non-module-scoped targets, expand to workspace libraries, transitive %include chains,
        # split-module siblings, and files that %requires the module(s)
        if (!info || info.scope != "module") {
            if (includeWorkspaceAll) {
                foreach string u in (keys loadMap) {
                    checkCancelled();
                    if (!exists stdModuleIndex{u}) {
                        reachable{u} = True;
                    }
                }
            }
            list<string> incQueue = ();
            code markReachable = sub (string dep) {
                if (reachable{dep} || !exists loadMap{dep}) {
                    return;
                }
                # Standard installed modules never load workspace files
                if (!inStd && exists stdModuleIndex{dep}) {
                    return;
                }
                reachable{dep} = True;
                push uriQueue, dep;
                push incQueue, dep;
                *hash<FileLoadInfo> dli = loadMap{dep};
                if (dli && dli.isModule && dli.moduleName && !targetModules{dli.moduleName}) {
                    targetModules{dli.moduleName} = True;
                    push modQueue, dli.moduleName;
                    foreach string mf in (keys moduleFiles{dli.moduleName}) {
                        if (!reachable{mf} && exists loadMap{mf} && (inStd || !exists stdModuleIndex{mf})) {
                            reachable{mf} = True;
                            push uriQueue, mf;
                            push incQueue, mf;
                        }
                    }
                }
            };
            int mi = 0;
            int ui = 0;
            int ii = 0;
            while (mi < modQueue.size() || ui < uriQueue.size() || ii < incQueue.size()) {
                checkCancelled();
                if (ii < incQueue.size()) {
                    string cur = incQueue[ii++];
                    foreach string nb in (keys includeAdj{cur}) {
                        markReachable(nb);
                    }
                    continue;
                }
                list<string> dependents = ();
                if (mi < modQueue.size()) {
                    string m = modQueue[mi++];
                    dependents = keys revReqMod{m} ?? ();
                } else {
                    string tu = uriQueue[ui++];
                    dependents = keys revReqUri{tu} ?? ();
                }
                foreach string dep in (dependents) {
                    markReachable(dep);
                }
            }
        }

        list<string> openUris = ();
        list<FileIndex> idxList = ();
        foreach string candUri in (keys reachable) {
            checkCancelled();
            if (candUri == uri) {
                continue;
            }
            if (exists documents{candUri}) {
                push openUris, candUri;
                continue;
            }
            *FileIndex index = workspaceIndex{candUri} ?? (inStd ? stdModuleIndex{candUri} : NOTHING);
            if (index) {
                push idxList, index;
            }
        }
        cachedReach = {"openUris": openUris, "indexes": idxList};
        cachedReachableBySeed{reachKey} = cachedReach;
        }

        # Step 3: Materialize only reachable files that actually contain the identifier
        foreach string openUri in (cachedReach.openUris) {
            if (exists documents{openUri}) {
                ret{openUri} = documents{openUri};
                openVersions{openUri} = documents{openUri}.getVersion();
            }
        }
        int checkedCount = 0;
        foreach FileIndex index in (cachedReach.indexes) {
            if ((++checkedCount & 63) == 0) {
                checkCancelled();
                if (doc.getVersion() != startVersion) {
                    throw "QLS-REQUEST-CANCELLED", "document changed during reference search";
                }
            }
            if (index.mayContainIdentifier(name) && index.sourceContains(name)) {
                addIndexedDocument(\ret, index);
            }
        }
        checkCancelled();
        if (doc.getVersion() != startVersion) {
            throw "QLS-REQUEST-CANCELLED", "document changed during reference search";
        }
        return ret;
    }

    #! Computes and caches the list of URIs visible forward from uri via %requires / %include / libraries
    private:internal list<string> getForwardReachableUriList(string uri, bool includeStd, *hash<auto> prebuiltLg) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        string fwdKey = sprintf("%d|%s", wantStd ? 1 : 0, uri);
        *list<string> fwdUris = cachedFwdByUri{fwdKey};
        if (exists fwdUris) {
            return fwdUris;
        }
        hash<auto> lg = prebuiltLg ?? getUniverseLoadGraph(wantStd);
        hash<auto> loadMap = lg.loadMap;
        hash<auto> includeAdj = lg.includeAdj;
        hash<auto> moduleFiles = lg.moduleFiles;
        hash<string, bool> fwd = {uri: True};
        list<string> fq = (uri,);
        if (!exists stdModuleIndex{uri}) {
            foreach string libUri in (keys lg.libraryUris) {
                checkCancelled();
                if (!fwd{libUri}) {
                    fwd{libUri} = True;
                    push fq, libUri;
                }
            }
        }
        int fi = 0;
        while (fi < fq.size()) {
            checkCancelled();
            string cur = fq[fi++];
            foreach string nb in (keys includeAdj{cur}) {
                if (!fwd{nb} && exists loadMap{nb}) {
                    fwd{nb} = True;
                    push fq, nb;
                }
            }
            *hash<FileLoadInfo> cli = loadMap{cur};
            if (!cli) {
                continue;
            }
            if (cli.isModule && cli.moduleName) {
                foreach string mf in (keys moduleFiles{cli.moduleName}) {
                    if (!fwd{mf}) {
                        fwd{mf} = True;
                        push fq, mf;
                    }
                }
            }
            foreach string rm in (cli.requiredModules) {
                foreach string mf in (keys moduleFiles{rm}) {
                    if (!fwd{mf}) {
                        fwd{mf} = True;
                        push fq, mf;
                    }
                }
            }
            foreach string ru in (cli.requiredUris) {
                if (!fwd{ru} && exists loadMap{ru}) {
                    fwd{ru} = True;
                    push fq, ru;
                }
            }
        }
        fwdUris = keys fwd;
        cachedFwdByUri{fwdKey} = fwdUris;
        return fwdUris;
    }

    #! Returns a callback mapping a declaring URI to its set of forward-visible URIs for ClassGraph disambiguation
    private:internal code<*hash<string, bool>(string)> makeVisibleUrisLookup(bool includeStd) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        *hash<auto> lg;
        return *hash<string, bool> sub (string declUri) {
            if (!lg) {
                lg = getUniverseLoadGraph(wantStd);
            }
            list<string> uris = getForwardReachableUriList(declUri, wantStd, lg);
            return (map {$1: True}, uris) ?? {};
        };
    }

    #! Returns the cached finalized ClassGraph for workspaceIndex only
    private:internal hash<ClassGraph> getWorkspaceClassGraph() {
        if (!workspaceClassGraph) {
            hash<ClassGraph> graph();
            foreach FileIndex idx in (workspaceIndex.iterator()) {
                checkCancelled();
                idx.addToClassGraph(\graph);
            }
            FileIndex::finalizeQualifiedClassGraph(\graph, NOTHING, \checkCancelled(), makeVisibleUrisLookup(False));
            workspaceClassGraph = graph;
        }
        return workspaceClassGraph;
    }

    #! Returns the canonical file identity key for a URI (decoding URL escapes and resolving symlinks on disk)
    private:internal static string canonicalUriKey(string uri) {
        try {
            string path = Document::getFilePath(uri);
            if (is_file(path) || is_dir(path)) {
                return realpath(path);
            }
            return path;
        } catch () {
            return uri;
        }
    }

    #! Builds the combined directed class graph from cached indexes and live open documents
    private:internal hash<ClassGraph> getCombinedClassGraph(bool includeStd) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        if (wantStd && cachedCombinedClassGraphWithStd) {
            return cachedCombinedClassGraphWithStd;
        }
        if (!wantStd && cachedCombinedClassGraph) {
            return cachedCombinedClassGraph;
        }
        hash<string, bool> openKeys = {};
        foreach string openUri in (keys documents) {
            openKeys{QLSServer::canonicalUriKey(openUri)} = True;
        }
        bool hasOpenOverlap = False;
        if (openKeys) {
            foreach string wsUri in (keys workspaceIndex) {
                if (exists documents{wsUri} || openKeys{QLSServer::canonicalUriKey(wsUri)}) {
                    hasOpenOverlap = True;
                    break;
                }
            }
            if (!hasOpenOverlap && wantStd) {
                foreach string stdUri in (keys stdModuleIndex) {
                    if (exists documents{stdUri} || openKeys{QLSServer::canonicalUriKey(stdUri)}) {
                        hasOpenOverlap = True;
                        break;
                    }
                }
            }
        }
        if (hasOpenOverlap) {
            # An open document shadows a workspace or stdModuleIndex entry: build fresh excluding shadowed URIs
            hash<ClassGraph> graph();
            foreach hash<auto> i in (workspaceIndex.pairIterator()) {
                checkCancelled();
                if (!exists documents{i.key} && !openKeys{QLSServer::canonicalUriKey(i.key)}) {
                    i.value.addToClassGraph(\graph);
                }
            }
            if (wantStd) {
                foreach hash<auto> i in (stdModuleIndex.pairIterator()) {
                    checkCancelled();
                    if (!exists documents{i.key} && !openKeys{QLSServer::canonicalUriKey(i.key)}) {
                        i.value.addToClassGraph(\graph);
                    }
                }
            }
            foreach FileIndex idx in (getOpenDocumentIndexes()) {
                checkCancelled();
                idx.addToClassGraph(\graph);
            }
            FileIndex::finalizeQualifiedClassGraph(\graph, NOTHING, \checkCancelled(), makeVisibleUrisLookup(wantStd));
            if (wantStd) {
                cachedCombinedClassGraphWithStd = graph;
            } else {
                cachedCombinedClassGraph = graph;
            }
            return graph;
        }
        hash<ClassGraph> graph = (includeStd && stdModuleIndexLoaded)
            ? getIndexedClassGraph()
            : getWorkspaceClassGraph();
        list<string> addedClasses = ();
        hash<string, bool> addedBareNames = {};
        foreach FileIndex idx in (getOpenDocumentIndexes()) {
            checkCancelled();
            list<hash<IndexedClass>> clist = idx.getClasses();
            if (!clist) {
                continue;
            }
            idx.addToClassGraph(\graph);
            foreach hash<IndexedClass> cls in (clist) {
                push addedClasses, cls.qualifiedName;
                addedBareNames{cls.name} = True;
            }
        }
        if (addedClasses) {
            # Re-resolve newly added classes and any existing class referencing a newly added bare name
            hash<string, bool> toResolve = (map {$1: True}, addedClasses) ?? {};
            foreach hash<auto> kv in (graph.rawParents.pairIterator()) {
                checkCancelled();
                if (toResolve{kv.key}) {
                    continue;
                }
                foreach string p in (kv.value) {
                    if (addedBareNames{FileIndex::getLastComponent(p)}) {
                        toResolve{kv.key} = True;
                        break;
                    }
                }
            }
            FileIndex::finalizeQualifiedClassGraph(\graph, keys toResolve, \checkCancelled(),
                makeVisibleUrisLookup(wantStd));
        }
        if (wantStd) {
            cachedCombinedClassGraphWithStd = graph;
        } else {
            cachedCombinedClassGraph = graph;
        }
        return graph;
    }

    #! Collects directed canonical namespace-qualified ancestors (inclusive) of a canonical type name
    private:internal list<string> getTypeAncestors(string typeName, hash<ClassGraph> graph) {
        hash<string, bool> visited = {typeName: True};
        list<string> q = (typeName,);
        for (int qi = 0; qi < q.size(); ++qi) {
            checkCancelled();
            foreach string parent in (keys graph.qualifiedParents{q[qi]}) {
                if (!visited{parent}) {
                    visited{parent} = True;
                    push q, parent;
                }
            }
        }
        return q;
    }

    #! Collects the directed canonical class inheritance family (ancestors union descendants)
    private:internal list<string> getRelatedTypeFamily(string ownerType, bool includeStd,
            *hash<ClassGraph> prebuiltGraph) {
        hash<ClassGraph> graph = prebuiltGraph ?? getCombinedClassGraph(includeStd);
        hash<string, bool> result = {ownerType: True};

        # Directed walk up to ancestors (never crosses laterally into sibling subclasses)
        list<string> up = (ownerType,);
        for (int qi = 0; qi < up.size(); ++qi) {
            checkCancelled();
            foreach string parent in (keys graph.qualifiedParents{up[qi]}) {
                if (!result{parent}) {
                    result{parent} = True;
                    push up, parent;
                }
            }
        }

        # Directed walk down to descendants
        hash<string, bool> downSeen = {ownerType: True};
        list<string> down = (ownerType,);
        for (int qi = 0; qi < down.size(); ++qi) {
            checkCancelled();
            foreach string child in (keys graph.qualifiedChildren{down[qi]}) {
                if (!downSeen{child}) {
                    downSeen{child} = True;
                    result{child} = True;
                    push down, child;
                }
            }
        }
        return keys result;
    }

    #! Resolves the nearest canonical class in typeName or its ancestors that declares memberName, or NOTHING
    private:internal *string resolveInheritedMemberOwner(string typeName, string memberName, bool includeStd,
            hash<ClassGraph> graph) {
        list<string> ancestors = getTypeAncestors(typeName, graph);
        if (!ancestors) {
            return NOTHING;
        }
        hash<string, bool> memberClasses = {};
        foreach FileIndex idx in (getOpenDocumentIndexes()) {
            checkCancelled();
            map memberClasses{$1} = True, idx.getQualifiedClassesWithMember(memberName);
        }
        foreach FileIndex idx in (workspaceIndex.iterator()) {
            checkCancelled();
            map memberClasses{$1} = True, idx.getQualifiedClassesWithMember(memberName);
        }
        if (includeStd && stdModuleIndexLoaded) {
            foreach FileIndex idx in (stdModuleIndex.iterator()) {
                checkCancelled();
                map memberClasses{$1} = True, idx.getQualifiedClassesWithMember(memberName);
            }
        }
        foreach string cls in (ancestors) {
            if (memberClasses{cls}) {
                return cls;
            }
        }
        return NOTHING;
    }

    #! Returns cached bare-name -> canonical top-level/global decls map for indexed files
    private:internal hash<string, hash<string, bool>> getIndexedDeclsByBare(bool includeStd) {
        bool wantStd = includeStd && stdModuleIndexLoaded;
        if (wantStd && cachedAllDeclsByBare) {
            return cachedAllDeclsByBare;
        }
        if (!wantStd && cachedWorkspaceDeclsByBare) {
            return cachedWorkspaceDeclsByBare;
        }
        hash<string, hash<string, bool>> declMap = {};
        foreach FileIndex idx in (workspaceIndex.iterator()) {
            checkCancelled();
            idx.addTopLevelDeclsToMap(\declMap);
        }
        if (wantStd) {
            foreach hash<auto> i in (stdModuleIndex.pairIterator()) {
                checkCancelled();
                if (!exists workspaceIndex{i.key}) {
                    i.value.addTopLevelDeclsToMap(\declMap);
                }
            }
            cachedAllDeclsByBare = declMap;
        } else {
            cachedWorkspaceDeclsByBare = declMap;
        }
        return declMap;
    }

    #! Collects canonical top-level/global declarations matching bareName across indexed and open files
    private:internal list<string> collectKnownTopLevelDecls(string bareName, bool includeStd) {
        hash<string, bool> decls = {};
        hash<string, hash<string, bool>> idxMap = getIndexedDeclsByBare(includeStd);
        if (idxMap{bareName}) {
            decls += idxMap{bareName};
        }
        foreach FileIndex idx in (getOpenDocumentIndexes()) {
            checkCancelled();
            map decls{$1} = True, idx.getQualifiedTopLevelDecls(bareName);
        }
        return keys decls;
    }

    #! Finds references across documents
    /** @param doc the open document
        @param position the LSP position of the identifier
        @param includeDecl whether to include the declaration
        @param searchedDocs receives the documents searched, keyed by URI
        @param skippedUntyped receives counts of skipped untyped receivers per URI
        @param trackSkipped whether to track skipped untyped receivers
        @param strictRename when True, refuses uncertain/untyped origins and skips ambiguous sites
        @param searchStatus receives status hash (skipped_ambiguous, origin_ambiguous, origin_untyped)

        @return list of {uri, range} locations, or @ref nothing
    */
    private:internal *list<auto> findReferencesCrossDoc(Document doc, hash<auto> position, bool includeDecl,
            *reference<hash<string, Document>> searchedDocs, *reference<hash<auto>> skippedUntyped,
            bool trackSkipped = False, bool strictRename = False, *reference<hash<auto>> searchStatus) {
        int startVersion = doc.getVersion();
        *hash<auto> scopeInfo = doc.getReferenceScope(position);
        if (strictRename && scopeInfo && scopeInfo.is_untyped_receiver) {
            searchStatus = {"origin_untyped": True};
            return NOTHING;
        }
        hash<string, int> openVersions = {};
        bool searchedStd = False;
        hash<string, Document> docs = getReferenceCandidates(doc, position, scopeInfo, \openVersions, \searchedStd);
        searchedDocs = docs;
        *list<string> relatedTypes;
        *string memberOwner;
        hash<string, bool> knownTypesSet = {};
        list<string> knownDecls = ();

        bool needGraph = scopeInfo && (
            (scopeInfo.kind == "member" && scopeInfo.owner)
            || ((scopeInfo.kind == "unresolved" || scopeInfo.kind == "top_level")
                && scopeInfo.name && (scopeInfo.enclosing_class || scopeInfo.qualifier))
        );
        *hash<ClassGraph> graph;
        if (needGraph) {
            graph = getCombinedClassGraph(searchedStd);
        }

        if (scopeInfo && scopeInfo.kind == "member" && scopeInfo.owner) {
            string resolvedOwner = scopeInfo.owner;
            if (scopeInfo.owner_unresolved && graph) {
                *list<string> ambigCands;
                *string canon = FileIndex::resolveQualifiedName(
                    scopeInfo.owner_ns ?? "", scopeInfo.owner_leading_colons ?? False,
                    scopeInfo.owner, graph.qualifiedParents, graph.classesByBareName, \ambigCands);
                if (canon) {
                    resolvedOwner = canon;
                    memberOwner = canon;
                } else if (ambigCands) {
                    if (strictRename) {
                        searchStatus = {
                            "origin_ambiguous": True,
                            "ambiguous_candidates": ambigCands,
                        };
                        return NOTHING;
                    }
                    # Add all ambiguous classes to knownTypes so C++ knows about all of them
                    map knownTypesSet{$1} = True, ambigCands;
                }
            }
            if (graph && exists graph.qualifiedParents{resolvedOwner}) {
                relatedTypes = getRelatedTypeFamily(resolvedOwner, searchedStd, graph);
            } else if (!scopeInfo.owner_unresolved) {
                relatedTypes = getRelatedTypeFamily(resolvedOwner, searchedStd, graph);
            }
        } else if (scopeInfo && scopeInfo.kind == "unresolved" && scopeInfo.name
                && (scopeInfo.enclosing_class || scopeInfo.qualifier) && graph) {
            if (scopeInfo.enclosing_class) {
                *string declCls = resolveInheritedMemberOwner(
                    scopeInfo.enclosing_class, scopeInfo.name, searchedStd, graph);
                if (declCls) {
                    memberOwner = declCls;
                    relatedTypes = getRelatedTypeFamily(declCls, searchedStd, graph);
                }
            } else if (scopeInfo.qualifier) {
                *list<string> ambigCands;
                *string qCls = FileIndex::resolveQualifiedName(
                    scopeInfo.enclosing_ns ?? "", scopeInfo.qualifier_leading_colons ?? False,
                    scopeInfo.qualifier, graph.qualifiedParents, graph.classesByBareName, \ambigCands);
                if (qCls) {
                    *string declCls = resolveInheritedMemberOwner(qCls, scopeInfo.name, searchedStd, graph);
                    if (declCls) {
                        memberOwner = declCls;
                        relatedTypes = getRelatedTypeFamily(declCls, searchedStd, graph);
                    } else if (exists graph.qualifiedParents{qCls}) {
                        memberOwner = qCls;
                        relatedTypes = getRelatedTypeFamily(qCls, searchedStd, graph);
                    }
                } else if (ambigCands && strictRename) {
                    searchStatus = {
                        "origin_ambiguous": True,
                        "ambiguous_candidates": ambigCands,
                    };
                    return NOTHING;
                }
            }
        } else if (scopeInfo && scopeInfo.kind == "top_level" && scopeInfo.enclosing_class && scopeInfo.name && graph) {
            # If bare call inside a class inherits a method from a base class in another file, promote to Member
            *string declCls = resolveInheritedMemberOwner(
                scopeInfo.enclosing_class, scopeInfo.name, searchedStd, graph);
            if (declCls) {
                memberOwner = declCls;
                relatedTypes = getRelatedTypeFamily(declCls, searchedStd, graph);
            }
        }

        # Populate knownTypes for every class sharing a bare name with relatedTypes (O(1) via classesByBareName)
        if (graph && relatedTypes) {
            foreach string rt in (relatedTypes) {
                knownTypesSet{rt} = True;
                string bare = FileIndex::getLastComponent(rt);
                foreach string sib in (keys graph.classesByBareName{bare}) {
                    knownTypesSet{sib} = True;
                }
            }
        }
        # Populate knownDecls for non-local, non-hash-key, non-member targets so cross-file namespace shadowing is exact
        if (scopeInfo && scopeInfo.name && scopeInfo.scope != "local" && !scopeInfo.is_hash_key
                && scopeInfo.kind != "member" && !memberOwner) {
            knownDecls = collectKnownTopLevelDecls(scopeInfo.name, searchedStd);
        }

        *hash<auto> searchOpts;
        if (knownDecls || knownTypesSet || strictRename) {
            searchOpts = {};
            if (knownDecls) {
                searchOpts.known_decls = knownDecls;
            }
            if (knownTypesSet) {
                searchOpts.known_types = keys knownTypesSet;
            }
            if (strictRename) {
                searchOpts.strict_rename = True;
            }
        }

        *list<auto> rv = (trackSkipped || strictRename)
            ? doc.findReferencesCrossDoc(position, includeDecl, QLSServer::getTrees(docs),
                relatedTypes, \skippedUntyped, memberOwner, searchOpts, \searchStatus)
            : doc.findReferencesCrossDoc(position, includeDecl, QLSServer::getTrees(docs),
                relatedTypes, NOTHING, memberOwner, searchOpts);
        if (doc.getVersion() != startVersion) {
            throw "QLS-REQUEST-CANCELLED", "document changed during reference search";
        }
        foreach hash<auto> i in (openVersions.pairIterator()) {
            if (!exists documents{i.key} || documents{i.key}.getVersion() != i.value) {
                throw "QLS-REQUEST-CANCELLED", "open candidate document changed during reference search";
            }
        }
        return rv;
    }

    #! Number of files that only declare the identifier searched per round of cross-document definition resolution
    const DefinitionBatchSize = 32;

    #! Resolves a definition across documents
    /** The definition resolution in @c astparser looks up declarations by name: the identifier itself, and the
        classes on the inheritance path from a class used in the document to the class that declares a member with
        the identifier's name.  Only the files that declare these classes are parsed for the first search, together
        with the open documents.  The files that declare the identifier are then added in batches; files are always
        searched in the order of the indexes, so the first declaration found is the same as if all files were
        searched, without parsing every file that declares the name.

        @param doc the open document
        @param position the LSP position of the identifier

        @return list of {uri, range} locations, or @ref nothing
    */
    private:internal *list<auto> resolveDefinitionCrossDoc(Document doc, hash<auto> position) {
        string uri = doc.getUri();
        hash<string, Document> base = getOtherOpenDocuments(uri);

        # the names that the search can look up
        hash<string, bool> lookupNames = {};
        *string name = QLSServer::getIdentifierAt(doc, position);
        if (name) {
            lookupNames{name} = True;
        }
        *hash<auto> symbolInfo = doc.findSymbolInfo(position);
        if (symbolInfo.name) {
            lookupNames{symbolInfo.name} = True;
            lookupNames{FileIndex::getLastComponent(symbolInfo.name)} = True;
        }
        if (!lookupNames) {
            return doc.resolveDefinitionCrossDoc(position, QLSServer::getTrees(base));
        }

        list<hash<string, FileIndex>> searchIndexes = getSearchIndexes();

        # the qualified class graph of all open and indexed files
        list<FileIndex> openIndexes = getOpenDocumentIndexes();
        hash<ClassGraph> graph = getCombinedClassGraph(True);
        hash<string, hash<string, bool>> parents = graph.qualifiedParents;
        hash<string, hash<string, bool>> children = graph.qualifiedChildren;

        # the canonical classes that declare a member with one of the names
        hash<string, bool> memberClasses = {};
        code<nothing(FileIndex)> addMemberClasses = sub (FileIndex index) {
            foreach string lookupName in (keys lookupNames) {
                map memberClasses{$1} = True, index.getQualifiedClassesWithMember(lookupName);
            }
        };
        map addMemberClasses($1), openIndexes;
        foreach hash<string, FileIndex> indexes in (searchIndexes) {
            map addMemberClasses($1), indexes.iterator();
        }

        # the canonical classes named in the document and their ancestors
        hash<string, bool> ancestors = {};
        list<string> todo = ();
        foreach string ident in (keys doc.getIdentifiers()) {
            if (graph.classesByBareName{ident}) {
                todo += keys graph.classesByBareName{ident};
            }
        }
        while (todo) {
            string cls = shift todo;
            if (!ancestors{cls}) {
                ancestors{cls} = True;
                todo += keys parents{cls} ?? ();
            }
        }

        # the canonical classes that declare a member with the name, and their descendants
        hash<string, bool> descendants = {};
        todo = keys memberClasses ?? ();
        while (todo) {
            string cls = shift todo;
            if (!descendants{cls}) {
                descendants{cls} = True;
                todo += keys children{cls} ?? ();
            }
        }

        # the canonical classes that can be on the inheritance path
        hash<string, bool> pathClasses = (map {$1: True}, keys ancestors, descendants{$1}) ?? {};

        # the files needed for every search, and the files that only declare a name in search order
        hash<string, bool> pathFiles = {};
        list<string> declaringFiles = ();
        foreach hash<string, FileIndex> indexes in (searchIndexes) {
            foreach FileIndex index in (indexes.iterator()) {
                checkCancelled();
                string indexUri = index.getUri();
                if (indexUri == uri) {
                    continue;
                }
                if (pathClasses && (select index.getClasses(), pathClasses{$1.qualifiedName})) {
                    pathFiles{indexUri} = True;
                } else if (select keys lookupNames, index.declares($1)) {
                    push declaringFiles, indexUri;
                }
            }
        }

        int next = 0;
        while (True) {
            # search the files in the same order as all files would be searched, so that the first declaration
            # found is the same
            hash<string, bool> searchFiles = pathFiles;
            for (int end = next + DefinitionBatchSize; next < end && next < declaringFiles.size(); ++next) {
                searchFiles{declaringFiles[next]} = True;
            }
            hash<string, Document> docs = base;
            foreach hash<string, FileIndex> indexes in (searchIndexes) {
                foreach FileIndex index in (indexes.iterator()) {
                    checkCancelled();
                    if (searchFiles{index.getUri()}) {
                        addIndexedDocument(\docs, index);
                    }
                }
            }
            *list<auto> defs = doc.resolveDefinitionCrossDoc(position, QLSServer::getTrees(docs));
            if (defs || next >= declaringFiles.size()) {
                return defs;
            }
        }
    }

    #! Returns information about the symbol indexes and the syntax tree cache
    /** Open documents keep their syntax trees; other workspace and standard module files are only kept as symbol
        indexes, and their syntax trees are parsed for requests and kept in a cache of limited size.

        @return the current number of indexed files and symbols and the state of the syntax tree cache

        @par Example
        @code{.py}
hash<IndexInfo> info = server.getIndexInfo();
printf("%d files indexed, %d syntax trees cached\n", info.workspaceFiles, info.cachedTrees);
        @endcode
    */
    hash<IndexInfo> getIndexInfo() {
        int workspaceSymbols = 0;
        map workspaceSymbols += $1.getSymbolCount(), workspaceIndex.iterator();
        return <IndexInfo>{
            "workspaceFiles": workspaceIndex.size(),
            "workspaceSymbols": workspaceSymbols,
            "stdModulesLoaded": stdModuleIndexLoaded,
            "stdModuleFiles": stdModuleIndex.size(),
            "openDocuments": documents.size(),
            "cachedTrees": treeCache.size(),
            "cachedTreeSourceSize": treeCache.getTotalSize(),
            "treeCacheSize": treeCache.getMaxSize(),
            "pendingFiles": pendingWorkspaceFiles.size() + pendingStdFiles.size(),
        };
    }

    #! Returns the class graph of the indexed files that are searched for cross-document results
    private:internal hash<ClassGraph> getIndexedClassGraph() {
        if (!indexedClassGraph) {
            hash<ClassGraph> graph();
            foreach hash<string, FileIndex> indexes in (getSearchIndexes()) {
                foreach FileIndex idx in (indexes.iterator()) {
                    checkCancelled();
                    idx.addToClassGraph(\graph);
                }
            }
            FileIndex::finalizeQualifiedClassGraph(\graph, NOTHING, \checkCancelled(), makeVisibleUrisLookup(True));
            indexedClassGraph = graph;
        }
        return indexedClassGraph;
    }

    #! Returns a symbol index for every open document
    private:internal list<FileIndex> getOpenDocumentIndexes() {
        return map $1.getIndex(), documents.iterator();
    }

    #! Returns the symbol indexes of all open and indexed files, in search order
    /** @param includeStdModules whether to include the standard module indexes if they are loaded
    */
    private:internal list<FileIndex> getAllIndexes(bool includeStdModules = True) {
        list<FileIndex> ret = getOpenDocumentIndexes();
        ret += workspaceIndex.values();
        if (includeStdModules && stdModuleIndexLoaded) {
            ret += stdModuleIndex.values();
        }
        return ret;
    }

    #! Finds matching symbols in the open documents and the workspace index
    /** @param query search query
        @param exactMatch whether to only find exact matches

        @return list of symbols
    */
    private:internal list<auto> findWorkspaceSymbols(string query, bool exactMatch) {
        list<auto> symbols = ();
        map symbols += $1.getIndex().findMatchingSymbols(query, exactMatch), documents.iterator();
        map symbols += $1.findMatchingSymbols(query, exactMatch), workspaceIndex.iterator();
        return symbols;
    }

    #! Finds matching symbols in the standard module index, loading it if necessary
    /** @param query search query
        @param reason the reason for loading the index, for logging

        @return list of symbols
    */
    private:internal list<auto> findStdModuleSymbols(string query, string reason) {
        if (backgroundIndexing && !stdModuleIndexLoaded) {
            list<auto> symbols = ();
            map symbols += $1.findMatchingSymbols(query, True), stdIndexPartial.iterator();
            return symbols;
        }
        ensureStdModuleIndex(reason);
        list<auto> symbols = ();
        map symbols += $1.findMatchingSymbols(query, True), stdModuleIndex.iterator();
        return symbols;
    }

    #! "textDocument/definition" method handler
    private *string meth_td_definition(hash<auto> request) {
        # validate request
        if (!request.hasKey("params")) {
            return ErrorResponse::invalidRequest(request, "required attribute 'params' is missing");
        }
        *string validation = ParamValidator::textDocumentPositionParams(request, request.params);
        if (validation) {
            return validation;
        }

        if (ignoredUris{request.params.textDocument.uri}) {
            log(2, "'textDocument/definition' request for ignored URI '%s'",
                request.params.textDocument.uri);
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        if (!exists documents{request.params.textDocument.uri}) {
            return ErrorResponse::nonExistentDocument(request);
        }

        # get the document
        Document doc = documents{request.params.textDocument.uri};

        # try single-document resolveDefinition first (handles locals, params, members)
        *list<auto> resolved = doc.resolveDefinition(request.params.position);
        if (resolved) {
            return make_jsonrpc_response(jsonRpcVer, request.id, resolved);
        }

        # try cross-document definition resolution (inheritance, cross-file declarations)
        if (documents.size() > 1 || workspaceIndex || (stdModuleIndexLoaded && stdModuleIndex)) {
            resolved = resolveDefinitionCrossDoc(doc, request.params.position);
            if (resolved) {
                return make_jsonrpc_response(jsonRpcVer, request.id, resolved);
            }
        }

        # fall back to cross-document keyword search
        *hash<auto> symbolInfo = doc.findSymbolInfo(request.params.position);
        if (!symbolInfo) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        # prepare search query
        string query = symbolInfo.name;
        {
            int lastDoubleColon = query.rfind("::");
            if (lastDoubleColon != -1) {
                query = query.substr(lastDoubleColon + 2);
            }
            if (query.equalPartial("*")) {
                query = query.substr(1);
            }
        }
        bool queryCanBeSourceSymbol = query =~ /^[A-Za-z_][A-Za-z0-9_]*$/;

        # find matching symbols in already parsed documents first
        list<auto> symbols = findWorkspaceSymbols(query, True);

        for (int i = symbols.size() - 1; i >= 0; i--) {
            if (SymbolUsageFastMap{string(symbolInfo.usage)}) {
                if (!SymbolUsageFastMap{string(symbolInfo.usage)}.contains(symbols[i].kind)) {
                    splice symbols, i, 1;
                }
            }
        }

        # prepare results
        list<auto> result = map $1.location, symbols;
        if (!result.empty()) {
            return make_jsonrpc_response(jsonRpcVer, request.id, result);
        }

        if (!queryCanBeSourceSymbol) {
            return make_jsonrpc_response(jsonRpcVer, request.id, ());
        }

        symbols = findStdModuleSymbols(query, "definition: " + query);

        for (int i = symbols.size() - 1; i >= 0; i--) {
            if (SymbolUsageFastMap{string(symbolInfo.usage)}) {
                if (!SymbolUsageFastMap{string(symbolInfo.usage)}.contains(symbols[i].kind)) {
                    splice symbols, i, 1;
                }
            }
        }

        result = map $1.location, symbols;
        return make_jsonrpc_response(jsonRpcVer, request.id, result);
    }
}

#! ASTSymbolKind to CompletionItem.kind mapping
const CSTSymbolKindMap = {
    string(ASTSymbolKind.Function): "function",
    string(ASTSymbolKind.Class): "class",
    string(ASTSymbolKind.Method): "method",
    string(ASTSymbolKind.Property): "member",
    string(ASTSymbolKind.Field): "member",
    string(ASTSymbolKind.Variable): "variable",
    string(ASTSymbolKind.Constant): "constant",
    string(ASTSymbolKind.Namespace): "namespace",
    string(ASTSymbolKind.Enum): "enum",
    string(ASTSymbolKind.Constructor): "method",
    string(ASTSymbolKind.Interface): "hashdecl",
    string(ASTSymbolKind.Module): "namespace",
    string(ASTSymbolKind.TypeAlias): "type_parameter",
};

#! Completion provider using CSTSearcher for static analysis
/** This provider resolves symbols from the parsed syntax tree of the current document.
*/
class CSTCompletionProvider inherits QoreCodeCompletion::AbstractCompletionProvider {
    #! The symbol types of builtin metadata entries that are completed as visible symbols
    const VisibleMetadataSymbolTypes = {
        "class": True,
        "function": True,
        "constant": True,
        "hashdecl": True,
        "enum": True,
        "namespace": True,
    };

    private {
        Document doc;
        hash<auto> position;
        #! Metadata indexes for builtin symbol completion (may be empty)
        hash<string, list<hash<auto>>> metaByName;
        hash<string, hash<auto>> metaClassByName;
        #! Single-char prefix index for fast lookup
        hash<string, list<string>> metaPrefixIndex;
        #! Resolves the builtin types of receivers (may be NOTHING)
        *BuiltinResolver builtinResolver;
        #! Returns True for names declared in the source code, which are not builtin symbols
        *BuiltinSourceNameCheck isSourceName;
    }

    constructor(Document doc, hash<auto> position,
            *hash<string, list<hash<auto>>> metaByName,
            *hash<string, hash<auto>> metaClassByName,
            *hash<string, list<string>> metaPrefixIndex,
            *BuiltinResolver builtinResolver,
            *BuiltinSourceNameCheck isSourceName) {
        self.doc = doc;
        self.position = position;
        self.metaByName = metaByName ?? {};
        self.metaClassByName = metaClassByName ?? {};
        self.metaPrefixIndex = metaPrefixIndex ?? {};
        self.builtinResolver = builtinResolver;
        self.isSourceName = isSourceName;
    }

    int getParseOptions() {
        return doc.getParseDirectiveOptions();
    }

    #! Returns the Markdown description of the doc comment of a symbol in the source, or NOTHING
    private static *string getDocumentation(*string docComment) {
        return docComment ? QLSServer::parseDocComment(docComment).description : NOTHING;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getVisibleSymbols(string prefix) {
        *list<auto> symbols = doc.findScopeSymbolsDetailed(position);

        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;

        if (symbols) {
            foreach hash<auto> sym in (symbols) {
                string name = sym.name;
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    string kind = CSTSymbolKindMap{string(sym.kind)} ?? "variable";
                    bool callable = kind == "function" || kind == "method";
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": kind,
                        "documentation": CSTCompletionProvider::getDocumentation(sym.docComment),
                        "isCallable": callable,
                    };
                }
            }
        }

        # add builtin symbols from metadata (classes, functions, constants)
        # use the prefix index for fast single-character lookups
        if (metaByName && prefix.length() >= 1) {
            # get candidate names from the prefix index using the first character
            string key = prefix[0].lwr();
            *list<string> candidates = metaPrefixIndex{key};
            foreach string name in (candidates) {
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    # a name can have entries of members too (the methods File::printf() and
                    # StreamWriter::printf() come before the function printf()), which are not visible symbols: use
                    # the first entry of a symbol that can be named without a receiver
                    *hash<auto> entry;
                    foreach hash<auto> e in (metaByName{name}) {
                        if (VisibleMetadataSymbolTypes{e.symbol_type}) {
                            entry = e;
                            break;
                        }
                    }
                    if (!entry) {
                        continue;
                    }
                    seen{name} = True;
                    string kind;
                    bool callable;
                    switch (entry.symbol_type) {
                        case "class":
                            kind = "class";
                            callable = True;
                            break;
                        case "function":
                            kind = "function";
                            callable = True;
                            break;
                        case "constant":
                            kind = "constant";
                            callable = False;
                            break;
                        case "hashdecl":
                            kind = "hashdecl";
                            callable = False;
                            break;
                        case "enum":
                            kind = "enum";
                            callable = False;
                            break;
                        case "namespace":
                            kind = "namespace";
                            callable = False;
                            break;
                        default:
                            continue;
                    }
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": kind,
                        "isCallable": callable,
                        "builtinName": entry.full_name,
                    };
                }
            }
        }

        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getClassNames(string prefix) {
        *list<auto> symbols = doc.findScopeSymbolsDetailed(position);

        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;

        if (symbols) {
            foreach hash<auto> sym in (symbols) {
                if (sym.kind == ASTSymbolKind.Class) {
                    string name = sym.name;
                    if (!seen{name}
                            && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                        seen{name} = True;
                        result += <QoreCodeCompletion::CompletionItem>{
                            "label": name,
                            "kind": "class",
                            "isCallable": True,
                        };
                    }
                }
            }
        }

        # add builtin classes from metadata
        if (metaClassByName && prefix.length()) {
            HashIterator it(metaClassByName);
            while (it.next()) {
                string name = it.getKey();
                # skip fully qualified names (only add unqualified)
                if (name.find("::") >= 0) {
                    continue;
                }
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "class",
                        "isCallable": True,
                        "builtinName": it.getValue().full_name,
                    };
                }
            }
        }

        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getInstanceMembers(string target, string prefix) {
        # Resolve the type of the target variable
        int targetCharacter = position.character - prefix.length() - 2;
        *string typeName = doc.getSymbolType({
            "line": position.line,
            "character": targetCharacter >= 0 ? targetCharacter : 0,
        });
        if (!typeName) {
            # Fall back: try the target name as a type directly
            typeName = target;
        }

        # the members of "*Item" and "Stack<int>" are those of the classes Item and Stack
        *list<auto> members = doc.findTypeMembers(QLSServer::getBaseTypeName(typeName), True);

        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;

        if (members) {
            foreach hash<auto> sym in (members) {
                string name = sym.name;
                if (name == "constructor" || name == "destructor" || name == "copy") {
                    continue;
                }
                # Skip static members for dot access
                if (sym.isStatic) {
                    continue;
                }
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    string kind = CSTSymbolKindMap{string(sym.kind)} ?? "variable";
                    bool callable = kind == "function" || kind == "method";
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": kind,
                        "documentation": CSTCompletionProvider::getDocumentation(sym.docComment),
                        "isCallable": callable,
                    };
                }
            }
        }

        # members of builtin types, including inherited members, the methods of the pseudo-classes of basic types
        # and the members of typed hashes; the receiver is resolved from the expression before the "." so calls such
        # as "now()." are also completed
        if (!result.size() && builtinResolver) {
            *hash<BuiltinType> type;
            if (targetCharacter >= 0) {
                *list<hash<AstExpressionLink>> chain = doc.getExpressionChain({
                    "line": position.line,
                    "character": targetCharacter,
                });
                if (chain) {
                    type = builtinResolver.resolve(chain, isSourceName).type;
                }
            }
            if (!type) {
                type = builtinResolver.getType(typeName, isSourceName);
            }
            if (type) {
                foreach hash<auto> entry in (builtinResolver.getInstanceMembers(type)) {
                    if (QoreCodeCompletion::CompletionEngine::matchesPrefix(entry.name, prefix)) {
                        bool method = entry.symbol_type != "member";
                        result += <QoreCodeCompletion::CompletionItem>{
                            "label": entry.name,
                            "kind": method ? "method" : "member",
                            "detail": entry.signature,
                            "documentation": entry.description,
                            "isCallable": method,
                            "builtinName": entry.full_name,
                        };
                    }
                }
            }
        }

        return result;
    }

    list<hash<QoreCodeCompletion::CompletionItem>> getScopeMembers(string target, string prefix) {
        *list<auto> members = doc.findTypeMembers(target, True);

        list<hash<QoreCodeCompletion::CompletionItem>> result = ();
        hash<string, bool> seen;

        if (members) {
            foreach hash<auto> sym in (members) {
                string name = sym.name;
                if (name == "constructor" || name == "destructor") {
                    continue;
                }
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    string kind = CSTSymbolKindMap{string(sym.kind)} ?? "variable";
                    bool callable = kind == "function" || kind == "method";
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": kind,
                        "documentation": CSTCompletionProvider::getDocumentation(sym.docComment),
                        "isCallable": callable,
                    };
                }
            }
        }

        # members of builtin namespaces, such as "Qore::Thread::"
        if (!result.size() && builtinResolver) {
            *hash<BuiltinType> type = builtinResolver.resolve((<AstExpressionLink>{
                "kind": "name",
                "name": target,
                "range": {},
            },), isSourceName).type;
            if (type.ns) {
                foreach hash<auto> entry in (builtinResolver.getScopeMembers(type)) {
                    if (QoreCodeCompletion::CompletionEngine::matchesPrefix(entry.name, prefix)) {
                        result += <QoreCodeCompletion::CompletionItem>{
                            "label": entry.name,
                            "kind": entry.symbol_type,
                            "detail": entry.signature,
                            "documentation": entry.description,
                            "isCallable": entry.symbol_type == "function",
                            "builtinName": entry.full_name,
                        };
                    }
                }
            }
        }

        # metadata fallback for builtin class static members
        if (!result.size() && metaClassByName{target}) {
            hash<auto> ci = metaClassByName{target};
            foreach hash<auto> m in (ci.static_methods) {
                string name = m.name;
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "method",
                        "isCallable": True,
                        "builtinName": m.full_name,
                    };
                }
            }
            foreach hash<auto> m in (ci.instance_methods) {
                string name = m.name;
                if (name == "constructor" || name == "destructor") {
                    continue;
                }
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "method",
                        "isCallable": True,
                        "builtinName": m.full_name,
                    };
                }
            }
            foreach hash<auto> c in (ci.constants) {
                string name = c.name;
                if (!seen{name}
                        && QoreCodeCompletion::CompletionEngine::matchesPrefix(name, prefix)) {
                    seen{name} = True;
                    result += <QoreCodeCompletion::CompletionItem>{
                        "label": name,
                        "kind": "constant",
                        "isCallable": False,
                        "builtinName": c.full_name,
                    };
                }
            }
        }

        return result;
    }
}

} # namespace QLS
