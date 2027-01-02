# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file McpServerHandler.qc @brief MCP Server class definition for the HttpServer module

/*  McpServerHandler.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %McpServerHandler namespace holds all public definitions in the %McpServerHandler module
public namespace McpServerHandler {
#! Takes the handler's read lock unless the calling thread already holds the write lock
/** Qore's @ref Qore::Thread::RWLock "RWLock" raises \c LOCK-ERROR when a thread that holds the write
    lock asks for a read lock.  A server that mutates its tool, resource, or prompt catalog
    under the handler's write lock — the natural pattern, since those maps are guarded by that
    same lock — would therefore be unable to announce the change from inside the critical
    section that made it, and would have to drop the lock first (opening a window in which
    clients see a catalog that has changed but has not been announced) or reach into the
    handler's internals.

    Holding the write lock is strictly stronger than holding a read lock, so in that case the
    snapshot is taken with no additional lock at all.

    @note this class is internal to the module.
*/
class McpHandlerReadLockHelper {
    private:internal {
        #! The lock to release in the destructor, if this helper acquired one
        *RWLock lck;
    }

    #! Acquires the read lock unless the current thread already holds the write lock
    constructor(RWLock rwl) {
        if (!rwl.writeLockOwner()) {
            lck = rwl;
            lck.readLock();
        }
    }

    #! Releases the read lock if it was acquired
    destructor() {
        if (lck) {
            lck.readUnlock();
        }
    }
}

#! MCP task status enum
public enum McpTaskStatus : string {
    #! Task is currently being processed
    Working = "working",
    #! Task requires additional input from the client
    InputRequired = "input_required",
    #! Task completed successfully
    Completed = "completed",
    #! Task failed with an error
    Failed = "failed",
    #! Task was cancelled
    Cancelled = "cancelled",
}

#! MCP task information
public hashdecl McpTaskInfo {
    #! Unique task identifier
    string taskId;

    #! Current task status
    string status;

    #! Human-readable status message
    *string statusMessage;

    #! When the task was created
    date createdAt;

    #! When the task was last updated
    date lastUpdatedAt;

    #! Time-to-live in milliseconds
    int ttl;

    #! Suggested poll interval in milliseconds
    int pollInterval;

    #! The method that created this task
    string method;

    #! Original request parameters
    *hash<auto> params;

    #! Task result (when completed)
    *hash<auto> result;

    #! Error information (when failed)
    *hash<auto> error;

    #! Session that owns this task
    /** Empty for tasks created for a \c modern client, which has no protocol session: such tasks are held in a
        session-free store and found by their \c taskId, and every request for them must also come from their
        @ref owner (see @ref mcpserverhandler_task_owner)
    */
    string sessionId;

    #! The identity of the creator of the task
    /** Set when the task is created from
        @ref McpServerHandler::McpServerHandler::getTaskOwner() "McpServerHandler::getTaskOwner()" for the request
        that created it: by default the authenticated principal of the request or, without one, its session;
        @ref nothing if the request had neither.  It is never sent to the client.

        @see @ref mcpserverhandler_task_owner
    */
    *string owner;

    #! The request context of the request that created the task
    /** A modern task resumed by \c tasks/update runs again with this context, so that it keeps the identity of its
        creator; it is never sent to the client
    */
    *hash<auto> creatorContext;

    #! Whether this task belongs to a modern client (tasks extension)
    bool modern = False;

    #! Server-to-client input requests this task is waiting on
    /** Set while @ref McpTaskStatus::InputRequired "status" is \c input_required; the client
        fulfills them with \c tasks/update.
    */
    *hash<auto> inputRequests;

    #! Client responses to @ref inputRequests, accumulated across \c tasks/update calls
    *hash<auto> inputResponses;

    #! Opaque server state carried across a task's input round trips
    auto requestState;

    #! The request ID that created this task (for cancellation tracking)
    *auto requestId;

    #! Optional progress token for notifications
    *string progressToken;

    #! Optional caller-provided idempotency key for task creation
    *string clientOperationId;

    #! Condition variable for blocking waits
    *Qore::Thread::Condition cond;

    #! Mutex for condition variable
    *Qore::Thread::Mutex lck;

    #! Whether the task has been cancelled
    bool cancelled = False;
}

#! MCP resource subscription information
public hashdecl McpResourceSubscription {
    #! URI of the subscribed resource
    string uri;

    #! Session that subscribed
    string sessionId;

    #! When the subscription was created
    date subscribedAt;
}

#! MCP resource template information
public hashdecl McpResourceTemplateInfo {
    #! URI template (RFC 6570)
    string uriTemplate;

    #! Name of the template
    string name;

    #! Optional human-readable title
    *string title;

    #! Description of the template
    *string description;

    #! MIME type of resources generated by this template
    *string mimeType;

    #! Optional annotations
    *hash<auto> annotations;

    #! Code to read the resource content
    /** Called with the request context and the resolved resource URI.
    */
    *code<auto(hash<auto>, string)> reader;
}

#! MCP progress notification information
public hashdecl McpProgressInfo {
    #! Progress token identifying the operation
    string progressToken;

    #! Current progress value
    int progress;

    #! Total progress value (if known)
    *int total;

    #! Human-readable progress message
    *string message;
}

#! MCP pending request (server to client) information
public hashdecl McpPendingRequest {
    #! Request ID
    auto requestId;

    #! Method name
    string method;

    #! When the request was sent
    date sentAt;

    #! Timeout in milliseconds
    int timeout_ms;

    #! Condition variable for blocking waits
    Qore::Thread::Condition cond;

    #! Mutex for condition variable
    Qore::Thread::Mutex lck;

    #! Response from client (when received)
    *hash<auto> response;

    #! Error from client (when received)
    *hash<auto> error;

    #! Whether response has been received
    bool completed = False;
}

#! MCP cancellation information
public hashdecl McpCancellationInfo {
    #! Request ID that was cancelled
    auto requestId;

    #! Reason for cancellation
    *string reason;

    #! Whether the cancellation has been processed
    bool processed = False;

    #! When the cancellation was received
    date receivedAt;
}

#! MCP tool declaration
public hashdecl McpToolInfo {
    #! The name of the tool
    string name;

    #! The description of the tool
    string description;

    #! The input type of the tool
    *hash<auto> input;

    #! If the input type has been fully initialized
    *bool input_initialized;

    #! If the tool call requires mapping from a "data" property
    *bool needs_map;

    #! The code to call the tool
    /** Called with the \c arguments member of the request, or — when the tool declares a
        \c "data" property — with that property's value, which need not be a hash.
    */
    code<auto(auto)> tool;

    #! MCP Apps metadata; see @ref McpServerHandler::McpServerHandler::registerUiTool()
    /** Reported to clients that negotiated the
        @ref McpClient::MCP_ExtensionUi "MCP Apps extension" as the tool's \c _meta.ui.
    */
    *hash<McpUiToolMeta> ui;

    #! Extra free-form info to store for the tool
    *hash<auto> extra;
}

#! MCP resource declaration
public hashdecl McpResourceInfo {
    #! The URI of the resource
    string uri;

    #! The name of the resource
    string name;

    #! The description of the resource
    string description;

    #! The MIME type of the resource
    string mimeType;

    #! The code to read the resource content
    /** Called with the request context and the resource URI.
    */
    *code<auto(hash<auto>, string)> reader;

    #! MCP Apps metadata; see @ref McpServerHandler::McpServerHandler::registerUiResource()
    /** Returned as the \c _meta.ui member of the \c resources/read content entry.
    */
    *hash<McpUiResourceMeta> ui;
}

#! MCP prompt declaration
public hashdecl McpPromptInfo {
    #! The name of the prompt
    string name;

    #! The description of the prompt
    string description;

    #! The arguments to the prompt
    *list<hash<auto>> arguments;

    #! The code to generate the prompt messages
    /** Called with the request context and the prompt arguments.
    */
    *code<auto(hash<auto>, *hash<auto>)> handler;
}

#! MCP tool call context
public hashdecl McpToolCallContext {
    #! The name of the tool
    string name;

    #! The description of the tool
    string description;

    #! The arguments to the tool
    *hash<auto> arguments;

    #! MCP session ID
    /** @note not set for requests using a
        \c modern protocol version, which has no sessions
    */
    *string sid;

    #! Network context
    hash<auto> cx;

    #! The MCP server handler (for cancellation checks)
    *McpServerHandler handler;

    #! Client responses to a previous \c InputRequiredResult, keyed by request identifier
    /** Set when the client retries a request that previously returned an
        \c InputRequiredResult; see
        @ref McpServerHandler::McpServerHandler::requestInput() "requestInput()"
    */
    *hash<auto> inputResponses;

    #! The server state carried through a Multi Round-Trip Request
    /** The value the server passed to
        @ref McpServerHandler::McpServerHandler::requestInput() "requestInput()" when it
        suspended the original request, recovered from the verified \c requestState the client
        echoed back
    */
    auto requestState;
}

# NOTE: MCP protocol constants (McpVersion, McpLogLevel, McpCompletionRefType enums,
# MCP_Version_Latest, AllMcpVersions, AllMcpLogLevels, McpSessionHeader)
# are imported and re-exported from the McpClient module

#! McpServer class definition; to be registered as a handler in the HttpServer class
/**
*/
public class McpServerHandler inherits JsonRpcHandler, ServerSentEventHandler {
    public {
        const IdTypeMap = {
            NT_STRING: True,
            NT_NUMBER: True,
            NT_FLOAT: True,
        };

        const McpSessionHeaderLwr = McpSessionHeader.lwr();

        #! Lower-case names of the standard modern request-metadata headers
        const McpProtocolVersionHeaderLwr = McpProtocolVersionHeader.lwr();
        const McpMethodHeaderLwr = McpMethodHeader.lwr();
        const McpNameHeaderLwr = McpNameHeader.lwr();
        const McpParamHeaderPrefixLwr = McpParamHeaderPrefix.lwr();

        #! The response to a legacy \c initialize request
        /** @note the advertised \c protocolVersion is the newest <i>handshake-based</i>
            revision; a client that sends \c initialize is by definition a legacy client, and
            \c 2026-07-28 has no \c initialize method
        */
        const ServerInfo = {
            "protocolVersion": MCP_Version_Latest_Legacy,
            "capabilities": {
                "logging": {},
                "prompts": {
                    "listChanged": True,
                },
                "resources": {
                    "subscribe": True,
                    "listChanged": True,
                },
                "tools": {
                    "listChanged": True,
                },
                "completions": {},
                "tasks": {
                    "list": {},
                    "cancel": {},
                    "requests": {
                        "tools": {
                            "call": {},
                        },
                    },
                },
            },
            "serverInfo": {
                "name": McpServerName,
                "version": McpServerVersion,
            }
        };

        #! Capabilities advertised to modern clients in the \c server/discover result
        /** Sampling, roots, and logging are deprecated in
            \c 2026-07-28 and are not advertised here;
            resource subscriptions are expressed through
            \c subscriptions/listen rather than a
            \c resources.subscribe capability, and tasks moved out of the core protocol into
            the \c tasks extension.
        */
        const ModernCapabilities = {
            "prompts": {
                "listChanged": True,
            },
            "resources": {
                "listChanged": True,
            },
            "tools": {
                "listChanged": True,
            },
            "completions": {},
            "extensions": {
                MCP_ExtensionTasks: {},
            },
        };

        #! Methods that were removed in \c 2026-07-28
        /** These remain fully functional for \c legacy
            clients, but a modern request for one is answered with \c -32601 (method not
            found) so that a client cannot silently depend on a removed feature.
        */
        const LegacyOnlyMethods = {
            "initialize": True,
            "notifications/initialized": True,
            "ping": True,
            "logging/setLevel": True,
            "resources/subscribe": True,
            "resources/unsubscribe": True,
            "tasks/result": True,
            "tasks/list": True,
        };

        #! Methods that only exist in \c 2026-07-28
        const ModernOnlyMethods = {
            "subscriptions/listen": True,
            "tasks/update": True,
        };

        #! Methods whose results carry cache hints, and the hints to report
        /** \c ttlMs is a freshness hint allowing clients to cache responses and reduce
            polling; \c cacheScope controls whether shared intermediaries may cache the
            response.  Both complement the \c listChanged notifications.
        */
        const CacheableMethods = {
            "server/discover": {"ttlMs": 3600000, "cacheScope": "public"},
            "tools/list": {"ttlMs": 60000, "cacheScope": "public"},
            "prompts/list": {"ttlMs": 60000, "cacheScope": "public"},
            "resources/list": {"ttlMs": 60000, "cacheScope": "public"},
            "resources/templates/list": {"ttlMs": 60000, "cacheScope": "public"},
            "resources/read": {"ttlMs": 0, "cacheScope": "private"},
        };

        #! Methods that may return an \c InputRequiredResult under the MRTR pattern
        const MrtrMethods = {
            "tools/call": True,
            "prompts/get": True,
            "resources/read": True,
        };

        #! Internal exception used to suspend a request pending client input
        /** Raised by
            @ref McpServerHandler::McpServerHandler::requestInput() "requestInput()" and caught
            by the @ref MrtrMethods "MRTR-capable methods", which convert it into an
            \c InputRequiredResult.  Tool implementations must not catch it.
        */
        const InputRequiredException = "MCP-INPUT-REQUIRED";

        #! The description of an error of application code as the client gets it by default
        /** See @ref formatToolError()
        */
        const ToolErrorMaskedDesc = "the details of the error are not given to the client; see the server log";

        #! Exceptions that must reach the client as JSON-RPC errors, not tool results
        /** A \c tools/call failure is normally reported as an \c isError tool result, because
            the tool ran and failed.  These codes mean the request itself was refused before
            any tool ran, so the client must see a JSON-RPC error it can act on rather than a
            result it would have to parse to discover that nothing happened.
        */
        const ProtocolErrorCodes = (
            "MCP-CAPABILITY-ERROR",
            "MCP-REQUEST-STATE-ERROR",
            "MCP-TASK-ERROR",
            "MCP-SESSION-ERROR",
        );

        #! The number of random bytes in a task ID (128 bits); see @ref generateTaskId()
        const TaskIdRandomBytes = 16;

        #! Client capability required to send each kind of server-to-client input request
        const InputRequestCapabilities = {
            "elicitation/create": "elicitation",
            "sampling/createMessage": "sampling",
            "roots/list": "roots",
        };

        #! The input description for tools that do not require any input
        const NoInputDescription = {
            "type": "object",
        };

        #! Default SSE handler options
        const SseHandlerOpts = {
            # JSON serialization is performed by this object when needed
            "data": "none",
        };

        #! Maximum name length for an MCP tool
        const MaxMcpToolNameLength = 60;

        #! Default session timeout in seconds (1 hour)
        const DefaultSessionTimeoutSecs = 3600;

        #! The most fixed allowed values a parameter's JSON schema lists as its \c "enum"
        /** A parameter with more fixed values is described by their number instead; its value is still validated
            when the tool is called.  Values that come from the connected system (reference data) are never listed,
            see @ref getReferenceDataDescription().
        */
        const MaxInlineEnumValues = 256;
    }

    private {
        #! Session timeout in seconds
        int session_timeout_secs = DefaultSessionTimeoutSecs;
        #! Registered tools: name -> tool
        hash<string, hash<McpToolInfo>> tmap;

        #! Registered resources: URI -> resource info
        hash<string, hash<McpResourceInfo>> rmap;

        #! Registered prompts: name -> prompt info
        hash<string, hash<McpPromptInfo>> pmap;

        #! Registered resource templates: uriTemplate -> template info
        hash<string, hash<McpResourceTemplateInfo>> rtmap;
        #! the patterns of the resource templates, compiled when a template is registered (qore#6603)
        hash<string, Regex> rtregex;

        #! Session map; session ID -> session info
        hash<string, hash<McpSessionInfo>> smap;

        #! Session ID map
        hash<string, int> sidmap;

        #! Cancellation markers retained after a session is removed while
        #! its background tool calls are still unwinding.
        hash<string, hash<string, bool>> cancelledRequestTombstones;

        #! Request ID counter
        int rid = 0;

        #! Default task TTL in milliseconds (5 minutes)
        int defaultTaskTtl = 300000;

        #! Default poll interval in milliseconds (5 seconds)
        int defaultPollInterval = 5000;

        #! Default poll interval suggested to modern clients, in milliseconds
        /** Polling is the primary completion mechanism in the
            \c tasks extension, so the suggested interval must
            suit short tasks; the session-scoped API that earlier protocol versions use has a
            blocking \c tasks/result and can afford a much longer interval.
        */
        int modernPollInterval = 250;

        #! Maximum tasks per legacy session
        int maxTasksPerSession = 100;

        #! Maximum total stored modern tasks across all callers (issue #9783)
        int maxModernTasks = 100;

        #! Maximum stored modern tasks per caller owner identity (issue #9783)
        int maxModernTasksPerCaller = 25;

        #! Sampling request timeout in milliseconds (60 seconds)
        int samplingTimeout = 60000;

        #! Elicitation request timeout in milliseconds (5 minutes)
        int elicitationTimeout = 300000;

        #! Whether requests using a modern (stateless) protocol version are served
        bool modern_enabled = True;

        #! Whether requests using a legacy (\c initialize handshake) protocol version are served
        bool legacy_enabled = True;

        #! Codec for the opaque MRTR \c requestState
        McpRequestState request_state();

        #! Active modern subscription streams; stream key -> stream
        hash<string, McpSubscriptionStream> submap;

        #! Subscription info for streams being established; HTTP connection ID -> info
        /** The SSE connection object is created by the HTTP server from <i>its</i> context
            hash while sending the reply, not from the copy this handler modified, so the
            subscription ID and negotiated notification filter cannot be passed through \c cx.
            They are parked here between @ref handleSubscriptionsListen() and
            @ref createConnectionIntern(), keyed by the HTTP connection ID that both see, since
            the reply may be sent from a different thread than the one that handled the
            request.  Access is serialized with the handler's read-write lock.
        */
        hash<string, hash<auto>> pending_subs;

        #! Server identity reported to clients; see @ref setServerInfo()
        hash<auto> server_info = {
            "name": McpServerName,
            "version": McpServerVersion,
        };

        #! Optional natural-language guidance returned by \c server/discover
        *string instructions;

        #! Tasks created for modern clients; task ID -> task info
        /** The \c tasks extension is session-free: a task ID
            is a durable handle that survives disconnects and can be polled from any
            connection, so modern tasks cannot live in the per-session map.
        */
        hash<string, hash<McpTaskInfo>> mtasks;

        #! Caller idempotency keys for modern tasks; owner-scoped key -> taskId
        /** Each key is the caller's \c clientOperationId scoped to the owner identity of the caller (see
            @ref getTaskOwner()), so that a caller can neither find nor displace the task of another caller with the
            same key
        */
        hash<string, string> mtask_operation_ids;

        #! Text names of every method registered with this handler
        /** JsonRpcHandler keeps its method table \c private:internal, so it is tracked here as
            well; a modern request for a method that is not registered must be answered with
            HTTP 404 and \c -32601 before dispatch, which requires knowing the method set up
            front.
        */
        hash<string, bool> method_names = {};
    }

    private:internal {
%ifdef QoreDebug
        #! @cond nodoc
        #! the test hook of getMaskedClientError() (see dbgSetMaskHook()); a debug build of the library only
        static *code<nothing()> mask_hook;
        #! @endcond
%endif

        #! the summary of a REST error response that throwClientError() made, by thread ID (see getRestResponseSummary())
        static hash<string, string> own_summaries;

        #! protects \a own_summaries
        static Mutex own_summaries_m();

        #! The cancel handlers of the requests in progress; see @ref addCallCancelHandler()
        McpCallCancelRegistry cancel_registry();

        #! The client error code of the error of application code that throwClientError() logged in the request
        #! that each thread runs (see enterClientErrorScope()), by thread ID; a key with no value is a request
        #! that has logged none; an error code can have any type, such as an integer (qore#9390)
        hash<string, auto> logged_client_errors;

        #! The most characters of upstream response data that an error given to the client has (qore#9390)
        /** See @ref mcpserverhandler_upstream_errors
        */
        const MaxClientResponseExcerptSize = 1024;

        #! The most characters of an error code or a description of an exception that the client gets, after masking
        #! (qore#9390)
        /** See @ref mcpserverhandler_upstream_errors
        */
        const MaxClientErrorTextSize = 2048;

        #! The keys of an exception argument whose values are message bodies, as the REST and HTTP clients give them
        #! (qore#9390)
        /** The text of a body is not given to the client; see @ref mcpserverhandler_upstream_errors
        */
        const ClientBodyKeys = {
            "body": True,
            "deserialized_body": True,
            "decoded_body": True,
            "response_body_raw": True,
            "response-body": True,
            "response-body-raw": True,
            "request_body": True,
            "request-body": True,
        };

        #! The deepest level of an exception argument whose message bodies are replaced (qore#9390)
        /** A hash or a list below it is given by its shape only; see @ref mcpserverhandler_upstream_errors
        */
        const MaxClientArgDepth = 8;

        #! The most elements of an exception argument whose message bodies are replaced (qore#9390)
        /** The elements after them are not given; see @ref mcpserverhandler_upstream_errors
        */
        const MaxClientArgElements = 1000;

        #! The description that the client gets when the error of an exception cannot be made safe (qore#9390)
        const ClientErrorFallbackDesc = "the error could not be given to the client; see the server log";

        #! The error code that the client gets when the error of an exception cannot be made safe and its error code
        #! is not a string (qore#9390)
        const ClientErrorFallbackCode = "MCP-SERVER-ERROR";
    }

    #! Registers a list of JSON-RPC methods with this handler
    /** Reimplemented to track the registered method names; see @ref method_names.

        @param methods the method definitions; see \c JsonRpcHandler::addMethods()
    */
    addMethods(list<auto> methods) {
        JsonRpcHandler::addMethods(methods);
        foreach hash<auto> m in (methods) {
            if (m.text.typeCode() == NT_STRING) {
                method_names{m.text} = True;
            }
        }
    }

    #! Creates the handler
    /**
    */
    constructor(Logger::LoggerInterface logger, HttpServer::AbstractAuthenticator auth)
            : JsonRpcHandler(logger, auth), ServerSentEventHandler(auth, SseHandlerOpts) {
        setupMethods();
    }

    #! Creates the handler
    /**
    */
    constructor(HttpServer::AbstractAuthenticator auth) : JsonRpcHandler(auth),
            ServerSentEventHandler(auth, SseHandlerOpts) {
        setupMethods();
    }

    #! Creates the handler with the default HTTP authenticator
    constructor() : JsonRpcHandler(new HttpServer::AbstractAuthenticator()), ServerSentEventHandler(SseHandlerOpts) {
        setupMethods();
    }

    #! Registers a tool
    registerTool(string name, string desc, *AbstractDataProviderType input, code<auto(auto)> tool, *bool input_initialized,
            *hash<auto> extra, *AbstractDataProvider prov) {
        tmap{name} = getTool(name, desc, input, tool, input_initialized, extra, prov);
    }

    #! Registers a tool whose input is described by a data type description
    /** The tool's input schema is the same as that of @ref registerTool() for a type with this description, but no
        type object is needed, so a tool can be registered from a description read from the data provider index
        without loading the provider module that defines the type.

        @param name the name of the tool
        @param desc the description of the tool
        @param input the description of the tool's input type, as returned by
        @ref DataProvider::AbstractDataProviderType::getInfo() "AbstractDataProviderType::getInfo()", if any
        @param tool the code to call the tool
        @param input_initialized if the input has been fully initialized
        @param extra extra free-form info to store for the tool
        @param prov a data provider to resolve reference data for allowed values, if any

        @throw TOOL-ARG-ERROR the description, or that of a type in it, is shortened
        (@ref DataProvider::DataTypeInfo::shortened "shortened")

        @par Example:
        @code{.py}
# the option's type is described in the data provider index; the Stripe module is not loaded
hash<auto> action = ProviderIndexUtil::tryGetActionMetadata("Stripe", "create-customer");
handler.registerToolWithTypeInfo("set-customer-address", "Sets a customer's address",
    action.options.address.type_info, \setCustomerAddress());
        @endcode
    */
    registerToolWithTypeInfo(string name, string desc, *hash<DataTypeInfo> input, code<auto(auto)> tool,
            *bool input_initialized, *hash<auto> extra, *AbstractDataProvider prov) {
        tmap{name} = getToolFromTypeInfo(name, desc, input, tool, input_initialized, extra, prov);
    }

    #! Unregisters a tool
    /** @param name the name of the tool to unregister
        @return True if the tool was unregistered, False if it was not found
    */
    bool unregisterTool(string name) {
        return exists remove tmap{name};
    }

    #! Returns a list of registered tool names
    list<string> getToolNames() {
        return keys tmap;
    }

    #! Checks if a tool is registered
    /** @param name the name of the tool
        @return True if the tool is registered
    */
    bool hasTools(string name) {
        return exists tmap{name};
    }

    #! Registers a resource
    /** @param uri the URI of the resource
        @param name the name of the resource
        @param desc the description of the resource
        @param mimeType the MIME type of the resource
        @param reader optional code to read the resource content; if not provided, the resource is not readable
    */
    registerResource(string uri, string name, string desc, string mimeType,
            *code<auto(hash<auto>, string)> reader) {
        rmap{uri} = <McpResourceInfo>{
            "uri": uri,
            "name": name,
            "description": desc,
            "mimeType": mimeType,
            "reader": reader,
        };
    }

    #! Registers an MCP Apps user interface resource
    /** Declares an interactive HTML interface that a tool registered with
        @ref registerUiTool() can reference.  The resource is served through the normal
        resource machinery, with the URI scheme and MIME type the
        @ref mcp_apps "MCP Apps extension" requires, and with the interface's Content
        Security Policy and permission requests attached as \c _meta.ui.

        Registering at least one interface resource is what makes the server advertise the
        extension in \c server/discover; see @ref getDiscoverCapabilities().

        @par Example:
        @code{.py}
handler.registerUiResource("ui://weather/dashboard", "weather_dashboard",
    "Interactive weather dashboard", html, <McpUiResourceMeta>{
        "csp": <McpUiResourceCsp>{
            "connectDomains": ("https://api.openweathermap.org",),
        },
        "prefersBorder": True,
    });
        @endcode

        @param uri the resource URI; must use the \c ui:// scheme
        @param name a human-readable display name for the interface
        @param desc a description of what the interface does and when to use it
        @param html the HTML5 document as a string or binary, or code returning it — the same
            reader signature @ref registerResource() uses
        @param ui_meta the interface's Content Security Policy, permission requests, sandbox
            domain and border preference

        @throw MCP-SERVER-ARG-ERROR the URI does not use the \c ui:// scheme, or \a html is
            neither a string nor callable

        @see
        - @ref registerUiTool()
        - @ref clientSupportsUi()
    */
    registerUiResource(string uri, string name, string desc, auto html,
            *hash<McpUiResourceMeta> ui_meta) {
        if (uri.substr(0, MCP_UiScheme.length()) != MCP_UiScheme) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("MCP Apps user interface resource URI %y must "
                "use the %y scheme", uri, MCP_UiScheme);
        }
        code<auto(hash<auto>, string)> reader;
        if (html.callp()) {
            reader = html;
        } else if (html.typeCode() == NT_STRING || html.typeCode() == NT_BINARY) {
            # binary content is served base64-encoded as the extension's "blob" member; the
            # resource read path already handles both
            data content = html;
            reader = auto sub (hash<auto> cx, string res_uri) { return content; };
        } else {
            throw "MCP-SERVER-ARG-ERROR", sprintf("MCP Apps user interface resource %y was given "
                "content of type %y; expecting an HTML document as a string or binary, or code "
                "returning one", uri, html.fullType());
        }
        rmap{uri} = <McpResourceInfo>{
            "uri": uri,
            "name": name,
            "description": desc,
            "mimeType": MCP_UiMimeType,
            "reader": reader,
            "ui": ui_meta,
        };
    }

    #! Registers a tool that renders its results in an MCP Apps user interface
    /** Identical to @ref registerTool() except that the tool declares \c _meta.ui referencing
        a \c ui:// resource registered with @ref registerUiResource().  A host that negotiated
        the @ref mcp_apps "MCP Apps extension" fetches that resource and renders the tool's
        results in a sandboxed iframe; every other client sees an ordinary tool.

        @par Graceful degradation
        The extension requires a user interface tool to keep working for hosts that cannot
        render one: it must still return a meaningful \c content array.  The tool's result is
        checked against that rule on every call — see @ref checkUiToolFallback().

        @param name the name of the tool
        @param desc the description of the tool
        @param input the input type of the tool
        @param tool the code implementing the tool
        @param ui the MCP Apps metadata; \c resourceUri is required and must name a resource
            registered with @ref registerUiResource()
        @param input_initialized if the input type has been fully initialized
        @param extra extra free-form info to store for the tool
        @param prov an optional data provider backing the tool

        @throw MCP-SERVER-ARG-ERROR \c resourceUri is missing, does not use the \c ui:// scheme,
            names a resource that is not registered, or \c visibility contains an unknown value

        @see @ref registerUiResource()
    */
    registerUiTool(string name, string desc, *AbstractDataProviderType input, code<auto(auto)> tool,
            hash<McpUiToolMeta> ui, *bool input_initialized, *hash<auto> extra,
            *AbstractDataProvider prov) {
        if (!ui.resourceUri.val()) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("tool %y declares MCP Apps metadata without a "
                "\"resourceUri\"", name);
        }
        if (ui.resourceUri.substr(0, MCP_UiScheme.length()) != MCP_UiScheme) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("tool %y references user interface resource %y, "
                "which does not use the %y scheme", name, ui.resourceUri, MCP_UiScheme);
        }
        # the extension requires the referenced resource to exist on the server; catching it
        # here turns a silent no-render in the host into an immediate, located error
        *hash<McpResourceInfo> res = rmap{ui.resourceUri};
        if (!res) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("tool %y references user interface resource %y, "
                "which is not registered; call registerUiResource() first (registered user "
                "interface resources: %y)", name, ui.resourceUri, getUiResourceUris());
        }
        if (res.mimeType != MCP_UiMimeType) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("tool %y references resource %y, which has MIME "
                "type %y; an MCP Apps user interface resource must have MIME type %y", name,
                ui.resourceUri, res.mimeType, MCP_UiMimeType);
        }
        foreach string v in (ui.visibility ?? ()) {
            if (v != McpUiVisibility::Model && v != McpUiVisibility::App) {
                throw "MCP-SERVER-ARG-ERROR", sprintf("tool %y declares unknown MCP Apps "
                    "visibility %y; known values: %y", name, v,
                    (McpUiVisibility::Model, McpUiVisibility::App));
            }
        }
        hash<McpToolInfo> info = getTool(name, desc, input, tool, input_initialized, extra, prov);
        info.ui = ui;
        tmap{name} = info;
    }

    #! Returns the URIs of every registered MCP Apps user interface resource
    list<string> getUiResourceUris() {
        list<string> rv = ();
        foreach string uri in (sort(keys rmap)) {
            if (rmap{uri}.mimeType == MCP_UiMimeType) {
                rv += uri;
            }
        }
        return rv;
    }

    #! Returns @ref True if this server has at least one MCP Apps user interface resource
    bool hasUiResources() {
        foreach hash<McpResourceInfo> info in (rmap.iterator()) {
            if (info.mimeType == MCP_UiMimeType) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if the client negotiated the MCP Apps extension for this request
    /** A client declares support by listing @ref McpClient::MCP_ExtensionUi "the extension identifier"
        in its capabilities with a \c mimeTypes member that includes
        @ref McpClient::MCP_UiMimeType "the user interface MIME type".  A client that declares
        the extension but no compatible MIME type cannot render anything, so it is treated as
        not supporting it.

        @param cx the request context

        @return @ref True if the client can render MCP Apps user interfaces
    */
    bool clientSupportsUi(hash<auto> cx) {
        *hash<auto> settings = getClientCapabilities(cx).extensions{MCP_ExtensionUi};
        if (!exists settings) {
            return False;
        }
        return inlist(MCP_UiMimeType, settings.mimeTypes ?? ());
    }

    #! Returns the capabilities the client declared, from whichever era it is speaking
    /** A modern request carries its capabilities in \c _meta on every request; a legacy client
        declares them once in \c initialize, and they live in its session for the rest of the
        connection.  An extension negotiated at handshake time — MCP Apps is negotiated exactly
        that way by a legacy client — is invisible to a per-request capability check unless the
        session is consulted as well.

        @param cx the request context

        @return the client's capabilities, or an empty hash if it declared none
    */
    hash<auto> getClientCapabilities(hash<auto> cx) {
        if (exists cx.mcp_client_capabilities) {
            return cx.mcp_client_capabilities;
        }
        if (!cx.mcp_session.val()) {
            return {};
        }
        McpHandlerReadLockHelper al(rwl);
        return smap{cx.mcp_session}.clientCapabilities ?? {};
    }

    #! Unregisters a resource
    /** @param uri the URI of the resource to unregister
        @return True if the resource was unregistered, False if it was not found
    */
    bool unregisterResource(string uri) {
        return exists remove rmap{uri};
    }

    #! Registers a prompt
    /** @param name the name of the prompt
        @param desc the description of the prompt
        @param arguments optional list of argument definitions for the prompt
        @param handler optional code to generate prompt messages; receives (context, arguments) and should return
            a list of message hashes with "role" and "content" keys
    */
    registerPrompt(string name, string desc, *list<hash<auto>> arguments,
            *code<auto(hash<auto>, *hash<auto>)> handler) {
        pmap{name} = <McpPromptInfo>{
            "name": name,
            "description": desc,
            "arguments": arguments,
            "handler": handler,
        };
    }

    #! Unregisters a prompt
    /** @param name the name of the prompt to unregister
        @return True if the prompt was unregistered, False if it was not found
    */
    bool unregisterPrompt(string name) {
        return exists remove pmap{name};
    }

    #! Returns the next request ID and increments the internal counter
    string getNextRequestId() {
        AutoWriteLock al(rwl);
        return "s" + rid++;
    }

    #! Enables or disables support for modern (stateless) protocol versions
    /** @param enabled if @ref False, requests carrying per-request protocol metadata are
            rejected with an \c UnsupportedProtocolVersionError naming the legacy versions this server supports

        @note disabling both eras leaves the server unable to serve any client
    */
    setModernEnabled(bool enabled) {
        modern_enabled = enabled;
    }

    #! Returns @ref True if modern (stateless) protocol versions are served
    bool getModernEnabled() {
        return modern_enabled;
    }

    #! Enables or disables support for legacy (\c initialize handshake) protocol versions
    /** Disabling legacy support makes this a modern-only server: \c initialize is rejected
        with an error naming the versions this server does support (legacy clients have no
        fall-forward mechanism, so this message may be the only diagnostic a user sees), and
        HTTP \c GET and \c DELETE on the MCP endpoint are answered with \c 405.

        @param enabled if @ref False, legacy requests are rejected
    */
    setLegacyEnabled(bool enabled) {
        legacy_enabled = enabled;
    }

    #! Returns @ref True if legacy (\c initialize handshake) protocol versions are served
    bool getLegacyEnabled() {
        return legacy_enabled;
    }

    #! Sets the natural-language guidance returned to clients by \c initialize and \c server/discover
    /** @param instructions guidance for LLMs on how to use this server effectively
    */
    setInstructions(*string instructions) {
        self.instructions = instructions;
    }

    #! Sets the server identity reported to clients
    /** Without this, every embedding server identifies itself to clients as
        \c QoreMcpServer, since the default comes from the
        @ref McpServerHandler::McpServerName "McpServerName" and
        @ref McpServerHandler::McpServerVersion "McpServerVersion" module constants.
        The identity is user-visible: clients show it in server listings and use it in
        logs and diagnostics.

        The value feeds both the legacy \c initialize result's \c serverInfo member and
        the modern \c _meta.\c io.modelcontextprotocol/serverInfo member attached to
        every response.

        @param name the server name
        @param version the server version
        @param extra additional members to merge into the identity (e.g. \c title,
            \c websiteUrl)

        @throw MCP-SERVER-ARG-ERROR the name or version is empty

        @see @ref getServerInfo()
    */
    setServerInfo(string name, string version, *hash<auto> extra) {
        if (!name.val() || !version.val()) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("server name (%y) and version (%y) must both "
                "be non-empty", name, version);
        }
        # NOTE: deliberately unlocked, like setInstructions(): this is a setup-time
        # configuration call, and getServerInfo() is called while building every modern
        # response — taking the handler's read-write lock there would make the identity
        # unreadable from any code path that already holds the write lock
        server_info = (extra ?? {}) + {
            "name": name,
            "version": version,
        };
    }

    #! Returns the server identity reported to clients
    /** Reimplement to compute the identity per server instance instead of setting it once
        with @ref setServerInfo().

        @return a hash with at least \c name and \c version members
    */
    hash<auto> getServerInfo() {
        return server_info;
    }

    #! Returns the protocol versions this server supports, newest first
    /** @return the versions reported in \c server/discover results and in
        \c UnsupportedProtocolVersionError
        \c data.supported members
    */
    list<string> getSupportedVersions() {
        list<string> rv = ();
        foreach string v in (McpSupportedVersions) {
            if (mcp_is_modern_version(v) ? modern_enabled : legacy_enabled) {
                rv += v;
            }
        }
        return rv;
    }

    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        # discard any error data left parked by a request that did not complete normally, so
        # that it cannot leak into this request on a reused thread
        McpCallContextHelper::takeErrorData();

        # The protocol era is a property of the request, not of the connection: modern MCP is
        # stateless, so a request that carries per-request protocol metadata is served
        # statelessly regardless of anything that came before it on the same connection.
        if (*hash<auto> req = getModernRequest(cx, b)) {
            return handleModernRequest(cx, hdr, b, req);
        }
        if (!legacy_enabled) {
            return rejectLegacyRequest(cx, hdr, b);
        }
        return handleLegacyRequest(cx, hdr, b);
    }

    #! Returns the parsed request if it declares a protocol version in its \c _meta member
    /** A request that carries \c protocolVersion in its
        parameters' \c _meta member is a modern request.  Bodies that are not a single JSON-RPC
        object, and bodies that cannot be parsed, are left to the legacy path so that the
        existing JSON-RPC error handling reports them.

        @param cx the HTTP context
        @param b the request body

        @return the parsed JSON-RPC request, or @ref nothing if this is not a modern request
    */
    private *hash<auto> getModernRequest(hash<auto> cx, *data b) {
        if (cx.hdr.method != "POST" || !b.val()) {
            return;
        }
        auto req;
        try {
            req = parse_json(b, json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
        if (req.typeCode() != NT_HASH || req.method.typeCode() != NT_STRING) {
            return;
        }
        return mcp_request_protocol_version(req.params).val() ? req : NOTHING;
    }

    #! Returns the parsed body if it is a JSON-RPC response rather than a request
    /** Protocol revisions up to 2025-11-25 let a server send requests to the client on the
        event stream; the client posts its answers back to the MCP endpoint as ordinary
        JSON-RPC responses.

        @param b the request body

        @return the parsed response, or @ref nothing if the body is not a JSON-RPC response
    */
    private *hash<auto> getClientResponse(*data b) {
        if (!b.val()) {
            return;
        }
        auto msg;
        try {
            msg = parse_json(b, json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
        if (msg.typeCode() != NT_HASH || !exists msg.id || msg.hasKey("method")) {
            return;
        }
        return msg.hasKey("result") || msg.hasKey("error") ? msg : NOTHING;
    }

    #! Serves a request that declares a modern protocol version
    private hash<HttpResponseInfo> handleModernRequest(hash<auto> cx, hash<auto> hdr, *data b,
            hash<auto> req) {
        string method = req.method;
        auto id = req.id;
        *hash<auto> params = req.params;
        string version = mcp_request_protocol_version(params);

        if (!modern_enabled || !mcp_is_modern_version(version)) {
            return makeMcpErrorResponse(400, id, MCP_Err_UnsupportedProtocolVersion,
                sprintf("this server does not implement MCP protocol version %y", version), {
                    "supported": getSupportedVersions(),
                    "requested": version,
                });
        }

        # the tool that the check of the headers looked up is handed on to the call of this request, which so looks
        # it up once; it is a value of the request, kept in this thread while the request is handled (qore#10176)
        *hash<auto> outer_call_tool = remove _mcp_call_tool;
        on_exit _mcp_call_tool = outer_call_tool;

        # Make the per-request protocol metadata visible before anything else runs, so that
        # validation hooks a subclass may override see the same context the method
        # implementations will; cx is copied into the method call by
        # JsonRpcHandler::callMethod().
        cx += {
            "mcp_modern": True,
            "mcp_version": version,
            "mcp_method": method,
            "mcp_client_capabilities": params._meta{MCP_MetaClientCapabilities} ?? {},
            "mcp_client_info": params._meta{MCP_MetaClientInfo},
            "mcp_log_level": params._meta{MCP_MetaLogLevel},
            "mcp_principal": getRequestPrincipal(cx, hdr),
        };

        # a JSON-RPC notification carries no id; this revision defines no header requirements
        # for notification POSTs, so header validation applies to requests only
        if (exists id) {
            if (*hash<auto> err = validateModernHeaders(cx, hdr, method, params, version)) {
                return makeMcpErrorResponse(400, id, MCP_Err_HeaderMismatch, err.message);
            }
            if (params._meta{MCP_MetaClientCapabilities}.typeCode() != NT_HASH) {
                return makeMcpErrorResponse(400, id, JRE_InvalidParams,
                    sprintf("request is missing the required %y member of its \"_meta\" field",
                        MCP_MetaClientCapabilities));
            }
        }

        if (LegacyOnlyMethods{method} || !isKnownMethod(method)) {
            return makeMcpErrorResponse(404, id, JRE_MethodNotFound,
                sprintf("this server does not implement method %y in MCP protocol version %y",
                    method, version));
        }

        # subscriptions/listen is answered with a long-lived SSE stream rather than a body, so
        # it cannot go through the JSON-RPC response path
        if (method == "subscriptions/listen") {
            return handleSubscriptionsListen(cx, hdr, b, req);
        }

        return decorateModernResponse(cx, JsonRpcHandler::handleRequest(cx, hdr, b));
    }

    #! Rejects a legacy request on a server configured to serve modern versions only
    /** Legacy clients have no fall-forward mechanism, so the error names the versions this
        server does support; that message may be the only diagnostic surfaced to the user.
    */
    private hash<HttpResponseInfo> rejectLegacyRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        if (cx.hdr.method == "GET" || cx.hdr.method == "DELETE") {
            return AbstractHttpRequestHandler::makeResponse({"Allow": "POST"}, 405,
                sprintf("this MCP endpoint only supports POST; MCP protocol sessions and the "
                    "GET event stream were removed in %s", MCP_Version_Latest));
        }
        auto id;
        if (b.val()) {
            try {
                id = parse_json(b, json_peer_parse_options()).id;
            } catch (hash<ExceptionInfo> ex) {
                # leave the id unset
            }
        }
        return makeMcpErrorResponse(400, id, MCP_Err_UnsupportedProtocolVersion,
            sprintf("this server does not implement handshake-based MCP protocol versions; "
                "supported versions: %y", getSupportedVersions()), {
                "supported": getSupportedVersions(),
            });
    }

    #! Returns the keys of the request context that the handler adds for its methods, which the code of a restricted
    #! %Program gets also when the request is filtered for it (qore#7724)
    /** The protocol state of the call: the protocol (\c mcp_modern, \c mcp_version, \c mcp_method), what the client
        declared (\c mcp_client_capabilities, \c mcp_client_info, \c mcp_log_level), the principal
        (\c mcp_principal) and the session (\c mcp_session); a subclass that adds keys of its own returns them
        with these

        @return the keys of the request context that the handler adds for its methods

        @see JsonRpcHandler::JsonRpcHandler::getRpcContextKeys()
    */
    private *list<string> getRpcContextKeys() {
        return ("mcp_modern", "mcp_version", "mcp_method", "mcp_client_capabilities", "mcp_client_info",
            "mcp_log_level", "mcp_principal", "mcp_session");
    }

    #! Returns the authenticated principal for a request, if any
    /** Used to bind MRTR @ref McpRequestState "request state" to the principal it was issued
        for, so that state minted for one user cannot be presented by another.  The default
        implementation returns the authenticated user from the HTTP context; reimplement in
        subclasses that authenticate differently.

        @param cx the HTTP context
        @param hdr the request headers

        @return the authenticated principal, or @ref nothing if the request is unauthenticated
    */
    *string getRequestPrincipal(hash<auto> cx, hash<auto> hdr) {
        return cx.user;
    }

    #! Returns @ref True if the given method is registered with this handler
    private bool isKnownMethod(string method) {
        return method_names{method} ?? False;
    }

    #! Builds an HTTP response carrying a JSON-RPC error
    /** @param code the HTTP status code
        @param id the JSON-RPC request ID, if any
        @param error_code the JSON-RPC error code
        @param message the error message
        @param data optional structured error data

        @return the HTTP response
    */
    private hash<HttpResponseInfo> makeMcpErrorResponse(int code, auto id, int error_code,
            string message, *hash<auto> data) {
        hash<auto!> err = {
            "code": error_code,
            "message": message,
        };
        if (data) {
            err.data = data;
        }
        return <HttpResponseInfo>{
            "code": code,
            "errlog": message,
            "hdr": {
                "Content-Type": MimeTypeJsonRpc,
            },
            "body": make_jsonrpc_error("2.0", id, err),
        };
    }

    #! Validates the standard modern request-metadata headers against the request body
    /** Servers must reject requests whose header values do not match the corresponding body
        values: different components in the network otherwise rely on different sources of
        truth (a load balancer routing on the header while the server executes on the body).

        @return @ref nothing if the headers are valid, otherwise a hash with a \c message key
            describing the first mismatch found
    */
    private *hash<auto> validateModernHeaders(hash<auto> cx, hash<auto> hdr, string method,
            *hash<auto> params, string version) {
        *string hdr_version = http_get_field(hdr, McpProtocolVersionHeaderLwr);
        if (!hdr_version.val()) {
            return {"message": sprintf("required header %y is missing", McpProtocolVersionHeader)};
        }
        if (hdr_version != version) {
            return {"message": sprintf("%s header value %y does not match the %y value %y in "
                "the request body", McpProtocolVersionHeader, hdr_version,
                MCP_MetaProtocolVersion, version)};
        }

        *string hdr_method = http_get_field(hdr, McpMethodHeaderLwr);
        if (!hdr_method.val()) {
            return {"message": sprintf("required header %y is missing", McpMethodHeader)};
        }
        if (hdr_method != method) {
            return {"message": sprintf("%s header value %y does not match the request body "
                "method %y", McpMethodHeader, hdr_method, method)};
        }

        *string name = mcp_name_header_value(method, params);
        *string hdr_name = http_get_field(hdr, McpNameHeaderLwr);
        if (exists name) {
            if (!exists hdr_name) {
                return {"message": sprintf("required header %y is missing for method %y",
                    McpNameHeader, method)};
            }
            string decoded;
            try {
                decoded = mcp_decode_header_value(hdr_name);
            } catch (hash<ExceptionInfo> ex) {
                return {"message": sprintf("%s header is malformed: %s", McpNameHeader, ex.desc)};
            }
            if (decoded != name) {
                return {"message": sprintf("%s header value %y does not match the request body "
                    "value %y", McpNameHeader, decoded, name)};
            }
        }

        return validateModernParamHeaders(cx, hdr, method, params);
    }

    #! Validates \c Mcp-Param-* headers against the tool's input schema and call arguments
    private *hash<auto> validateModernParamHeaders(hash<auto> cx, hash<auto> hdr, string method,
            *hash<auto> params) {
        # gather the Mcp-Param-* headers actually present on the request
        hash<string, string> present = {};
        foreach hash<auto> i in (http_get_fields(hdr).pairIterator()) {
            if (i.key.typeCode() == NT_STRING && i.value.typeCode() == NT_STRING
                && i.key.equalPartial(McpParamHeaderPrefixLwr)
                && i.key.size() > McpParamHeaderPrefixLwr.size()) {
                present{i.key} = i.value;
            }
        }

        hash<string, string> expected = {};
        if (method == "tools/call") {
            # the same lookup as for the call, whose result the call uses (qore#10176)
            *hash<McpToolInfo> info;
            if (params.name.typeCode() == NT_STRING) {
                try {
                    info = findToolForCall(cx, params.name);
                } catch (hash<ExceptionInfo> ex) {
                    # the call is not rejected over its headers: it raises the exception again when it looks the
                    # tool up, and so reports the error as a call does; it does not look the tool up again, as a
                    # tool found then would run without the check of the headers
                    _mcp_call_tool = {"name": params.name, "ex": ex};
                    return;
                }
                _mcp_call_tool = {"name": params.name, "info": info};
            }
            if (info) {
                try {
                    # validate against the schema the client was actually given
                    expected = mcp_extract_header_params(getToolInputSchema(cx, info),
                        params.arguments);
                } catch (hash<ExceptionInfo> ex) {
                    # an invalid annotation is a server-side defect, not a client error: do not
                    # reject the call over headers the client could not have known to send
                    error("tool %y has invalid %s annotations, not validating %s* headers: %s",
                        params.name, McpHeaderAnnotation, McpParamHeaderPrefix, log_get_masked_exception_desc(ex));
                    return;
                }
            }
        }

        hash<string, bool> expected_lwr = {};
        foreach hash<auto> i in (expected.pairIterator()) {
            string key = i.key.lwr();
            expected_lwr{key} = True;
            if (!present.hasKey(key)) {
                return {"message": sprintf("required header %y is missing", i.key)};
            }
            if (!modernParamHeaderMatches(present{key}, i.value)) {
                return {"message": sprintf("%s header value %y does not match the corresponding "
                    "request body value", i.key, present{key})};
            }
        }
        foreach string key in (keys present) {
            if (!expected_lwr{key}) {
                return {"message": sprintf("header %y does not correspond to any parameter of "
                    "method %y annotated with %y", key, method, McpHeaderAnnotation)};
            }
        }
        return;
    }

    #! Compares a received \c Mcp-Param-* header value with the expected encoded value
    /** Integer values are compared numerically rather than as strings, so that \c "42.0" and
        \c "42" are considered equal.
    */
    private bool modernParamHeaderMatches(string received, string expected) {
        string a;
        string e;
        try {
            a = mcp_decode_header_value(received);
            e = mcp_decode_header_value(expected);
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
        if (a == e) {
            return True;
        }
        # numeric comparison for integer parameters
        if (regex(a, "^-?[0-9]+(\\.0+)?$") && regex(e, "^-?[0-9]+(\\.0+)?$")) {
            return a.toNumber() == e.toNumber();
        }
        return False;
    }

    #! Adds the required per-result protocol members to a modern JSON-RPC response
    /** Every modern result must carry a \c resultType discriminator; servers should identify
        themselves in each result's \c _meta, and results of cacheable operations must carry
        \c ttlMs and \c cacheScope.  Error responses have their HTTP status corrected to match
        the JSON-RPC error they carry.

        Applying this centrally, rather than at each method's return statement, guarantees that
        no method can omit a required member.
    */
    private hash<HttpResponseInfo> decorateModernResponse(hash<auto> cx,
            hash<HttpResponseInfo> rv) {
        if (!rv.body.val()) {
            return rv;
        }
        auto msg;
        try {
            msg = parse_json(rv.body);
        } catch (hash<ExceptionInfo> ex) {
            return rv;
        }
        if (msg.typeCode() != NT_HASH) {
            return rv;
        }

        if (msg.hasKey("error")) {
            if (*hash<auto> data = McpCallContextHelper::takeErrorData()) {
                msg.error.data = data;
                rv.body = make_json(msg);
            }
            rv."code" = getModernErrorStatus(msg.error.code);
            return rv;
        }
        McpCallContextHelper::takeErrorData();
        if (!msg.hasKey("result") || msg.result.typeCode() != NT_HASH) {
            return rv;
        }

        hash<auto> result = msg.result;
        if (!result.resultType.val()) {
            result.resultType = McpResultType::Complete;
        }
        if (!result._meta{MCP_MetaServerInfo}) {
            result._meta{MCP_MetaServerInfo} = getServerInfo();
        }
        if (*hash<auto> cache = CacheableMethods{cx.mcp_method}) {
            result += cache - keys result;
        }
        msg.result = result;
        rv.body = make_json(msg);
        return rv;
    }

    #! Returns the HTTP status code that must accompany the given JSON-RPC error code
    private static int getModernErrorStatus(auto code) {
        switch (code) {
            case JRE_MethodNotFound:
                return 404;
            case MCP_Err_HeaderMismatch:
            case MCP_Err_MissingRequiredClientCapability:
            case MCP_Err_UnsupportedProtocolVersion:
            case JRE_InvalidParams:
                return 400;
        }
        return 200;
    }

    #! Serves a request using a legacy (\c initialize handshake) protocol version
    private hash<HttpResponseInfo> handleLegacyRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        *string session;
        # Track whether this is an SSE client (session from query param) vs streamable (session from header)
        bool sse_session = False;
        if (((cx.hdr.method == "GET") || (cx.hdr.method == "POST") || (cx.hdr.method == "DELETE"))
            && (session = http_get_field(hdr, McpSessionHeaderLwr)).val()) {
            # a session of another owner gets the same answer as a session that does not exist (qore#9327)
            if (!callerMayUseSession(cx, session)) {
                return AbstractHttpRequestHandler::makeResponse(404, "Session %y is invalid", session);
            }
        }
        if (!session.val() && cx.url.path =~ /\?/) {
            # a query parameter that carries a credential of the platform is the platform's: it is never the session,
            # which the code of the tools gets (qore#9161)
            hash<UriQueryInfo> info = parse_uri_query(withholdQueryCredentials(cx, cx.url.path));
            if (info.params.session.val()) {
                session = info.params.session;
                # Session from query parameter indicates an SSE client (2024-11-05 protocol)
                sse_session = True;
                # Validate session from query parameter; a session of another owner gets the same answer as a
                # session that does not exist (qore#9327)
                if (!callerMayUseSession(cx, session)) {
                    return AbstractHttpRequestHandler::makeResponse(404, "Session %y is invalid", session);
                }
            }
        }
        if (session.val()) {
            cx.mcp_session = session;
        }
        if (cx.hdr.method == "DELETE") {
            if (!session.val()) {
                return AbstractHttpRequestHandler::makeResponse(400, "Missing session ID in %y header to delete",
                    McpSessionHeader);
            }
            # The client has explicitly deleted the session: cancel any
            # in-progress tool execution so cooperative tools stop and any
            # waiters are released.  cancelSessionRequests() takes the write
            # lock itself and no-ops if the session is gone, so it must run
            # before the removal block.
            cancelSessionRequests(session, "session deleted by client");
            {
                AutoWriteLock al(rwl);
                # close all connections
                map $1.stop(), smap{session}.ssemap.iterator();
                # remove session
                remove smap{session};
            }
            return AbstractHttpRequestHandler::makeResponse(200, "Session %y deleted", session);
        }

        if (cx.hdr.method == "GET") {
            # make sure the client can accept an SSE stream response
            if (clientAcceptsSse(hdr)) {
                return ServerSentEventHandler::handleRequest(cx, hdr, b);
            }
            return AbstractHttpRequestHandler::makeResponse({"Allow": "GET, POST, DELETE"}, 405,
                "Client does not accept SSE responses");
        }

        # A body carrying an ID and a result or error, but no method, is the client's answer to
        # a request this server sent on the event stream (sampling, elicitation, or roots).  It
        # is not a JSON-RPC call, so it must be routed to the waiting request rather than
        # dispatched as a method — without this the server would block until its timeout.
        if (*hash<auto> response = getClientResponse(b)) {
            handleClientResponse(cx, response);
            return <HttpResponseInfo>{"code": 202};
        }

        # the session that initialize() creates for this request is a value of the request, kept in this thread
        # while the request is handled, not of the handler, which handles requests at the same time (qore#10176)
        *string outer_init_session = remove _mcp_init_session;
        on_exit _mcp_init_session = outer_init_session;
        hash<HttpResponseInfo> rv = JsonRpcHandler::handleRequest(cx, hdr, b);
        # Pick up session created by initialize() for streamable HTTP clients
        if (!session.val() && _mcp_init_session.val()) {
            session = _mcp_init_session;
            cx.mcp_session = session;
        }
        # Include session ID in response headers so client can track it
        if (session.val()) {
            rv.hdr{McpSessionHeader} = session;
        }
        # For SSE clients (2024-11-05 protocol), the response must be sent via the SSE
        # event stream, not in the HTTP response body.  SSE clients are identified by
        # having the session in the URL query parameter (not the Mcp-Session-Id header).
        # Streamable HTTP clients may also have SSE connections for notifications, but
        # their POST responses must still be returned in the HTTP body.
        if (sse_session) {
            *McpServerConnection conn;
            {
                AutoReadLock al(rwl);
                conn = smap{session}.ssemap.firstValue();
            }
            if (conn) {
                # Send the JSON-RPC response as a "message" event on the SSE stream; a notification has no
                # response, so nothing is sent for it
                if (exists rv.body) {
                    conn.send(<SseMessageInfo>{
                        "event": "message",
                        "data": rv.body,
                    });
                }
                return AbstractHttpRequestHandler::makeResponse(202, "");
            }
        }
        # For streamable HTTP sessions, return the response in the HTTP body per the
        # MCP streamable HTTP spec.
        return rv;
    }

    #! Returns the 2024-11-05 JSON-RPC compatible endpoint, if any
    /** For SSE clients using the 2024-11-05 protocol, this returns the URL path where
        clients should POST JSON-RPC requests. The default implementation returns "/"
        since the McpServerHandler handles POST requests at the same path as SSE
        connections.

        @param cx the HTTP context
        @param hdr the HTTP headers

        @return the relative URL path for posting JSON-RPC requests, or NOTHING to disable
        SSE support for 2024-11-05 protocol
    */
    *string getCompatV1Endpoint(hash<auto> cx, hash<auto> hdr) {
        # By default, POST endpoint is the same as the SSE endpoint
        return "/";
    }

    int getNextIdForSession(string session) {
        *AutoWriteLock al = rwl.writeLockOwner() ? NOTHING : new AutoWriteLock(rwl);
        return ++sidmap{session};
    }

    #! Creates the connection object for a new SSE stream
    /** A stream opened by a modern \c subscriptions/listen request must be an
        @ref McpSubscriptionStream "McpSubscriptionStream": the acknowledgment,
        the \c submap registration, and every notification delivered on the stream
        depend on it.  It is therefore built here, in the internal seam, and never
        routed through @ref getConnectionImpl() — a subclass overriding that
        documented factory to return its own connection type (a perfectly legitimate
        thing to do, and the reason this seam exists) would otherwise silently break
        \c subscriptions/listen: no acknowledgment, no notifications, a leaked
        \c pending_subs entry, and a session minted for a revision that has none.

        Everything else, including the legacy \c GET event stream, goes through
        @ref getConnectionImpl() as before.
    */
    private ServerSentEventConnection createConnectionIntern(Socket sock, hash<auto> cx,
            hash<auto> hdr, string cid) {
        *hash<auto> sub_info;
        {
            AutoWriteLock al(rwl);
            sub_info = remove pending_subs{cx.id.toString()};
        }
        if (sub_info) {
            hash<auto> sub_cx = remove sub_info.cx;
            return new McpSubscriptionStream(self, sock, cx + {"mcp_subscription": sub_info},
                hdr, cid, sub_cx);
        }
        # a legacy event stream without a session opens one: its owner is the identity of the request (qore#9327),
        # taken before the session is created
        *string owner = getSessionOwner(cx);
        ServerSentEventConnection conn = ServerSentEventHandler::createConnectionIntern(sock, cx, hdr, cid);
        if (conn instanceof McpServerConnection) {
            bindSessionOwner(cast<McpServerConnection>(conn).getSession(), owner);
        }
        return conn;
    }

    #! Called when a connection is established; creates the legacy SSE event stream connection
    /** Only reached for a legacy \c GET event stream — a modern \c subscriptions/listen
        stream is created in @ref createConnectionIntern() before this hook runs.

        @note legacy SSE connections use the 2024-11-05 protocol
    */
    ServerSentEventConnection getConnectionImpl(Socket sock, hash<auto> cx, hash<auto> hdr, string cid) {
        return new McpServerConnection(self, sock, cx, hdr, cid, McpVersion::V2024_11_05);
    }

    string getSessionId(hash<auto> hdr) {
        if ((*string s = http_get_field(hdr, McpSessionHeaderLwr)).val()) {
            # update last activity for existing session
            AutoWriteLock al(rwl);
            if (smap{s}) {
                smap{s}.last_activity = now_us();
            }
            return s;
        }
        string session;
%ifdef NoUuid
        session = get_random_string(50);
%else
        session = UUID::get();
%endif
        AutoWriteLock al(rwl);
        smap{session} = <McpSessionInfo>{
            "session": session,
            "last_activity": now_us(),
        };
        return session;
    }

    #! Returns the owner identity of a request for the legacy sessions that it opens and uses
    /** The identity is recorded as the owner of a legacy session when the session is opened, by \c initialize or by
        a legacy event stream (\c GET) without a session, and it is compared with that owner by @ref isSessionOwner() for every legacy request that names the session, in
        the \c Mcp-Session-Id header or in the \c session query parameter: \c POST, \c GET (the event stream) and
        \c DELETE.

        The default implementation returns @ref getTaskOwner() for the request without its session (\c mcp_session
        is removed from the context), so that an application that reimplements @ref getTaskOwner() gets the same
        identity for its sessions: \c "principal:" followed by the authenticated principal of the request, or
        @ref nothing if the request has none.

        This method is called outside the handler's locks.  An exception that it raises when a session is opened
        is raised to the client and no session is created; an exception that it raises when a session is used is
        logged and the session is treated as not owned by the caller.

        @param cx the request context

        @return the owner identity of the request, or @ref nothing if the request has none, in which case the
        session that it opens is accessible to every request without an identity that knows its ID

        @see @ref mcpserverhandler_task_owner
    */
    *string getSessionOwner(hash<auto> cx) {
        return getTaskOwner(cx - "mcp_session");
    }

    #! Returns @ref True if the request may use the given legacy session
    /** Called for every legacy request that names a session (see @ref getSessionOwner()).  A request for a session
        that it may not use gets exactly the same answer as a request for a session that does not exist (HTTP 404
        with the same message), so a caller cannot tell whether the session of another caller exists.

        The default implementation compares the owner of the session with @ref getSessionOwner() for the request:
        they must be equal, where @ref nothing equals only @ref nothing (and an empty string).  An application
        reimplements it to apply its own rule.

        This method is called outside the handler's locks; an exception that it raises is logged and the session is
        treated as not owned by the caller.

        @param cx the request context
        @param sessionId the ID of the session
        @param owner the owner identity recorded for the session, if any

        @return @ref True if the request may use the session

        @see @ref mcpserverhandler_task_owner
    */
    bool isSessionOwner(hash<auto> cx, string sessionId, *string owner) {
        return (owner ?? "") == (getSessionOwner(cx) ?? "");
    }

    #! Returns @ref True if the legacy session exists and the request may use it; fails closed
    private:internal bool callerMayUseSession(hash<auto> cx, string sessionId) {
        *string owner;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                return False;
            }
            owner = smap{sessionId}.owner;
        }
        try {
            return isSessionOwner(cx, sessionId, owner);
        } catch (hash<ExceptionInfo> ex) {
            error("session owner check failed for session %s; the session is treated as not owned by the caller: "
                "%s", McpServerHandler::getSessionLogId(sessionId), http_get_masked_exception_string(ex));
            return False;
        }
    }

    #! Records the owner of a new legacy session; the owner of a session is recorded only once
    private:internal bindSessionOwner(string sessionId, *string owner) {
        AutoWriteLock al(rwl);
        if (smap{sessionId} && !smap{sessionId}.ownerBound) {
            smap{sessionId}.owner = owner;
            smap{sessionId}.ownerBound = True;
        }
    }

    #! Sets the session timeout in seconds
    /** @param timeout_secs the timeout in seconds; 0 disables session timeout
    */
    setSessionTimeout(int timeout_secs) {
        session_timeout_secs = timeout_secs;
    }

    #! Returns the session timeout in seconds
    int getSessionTimeout() {
        return session_timeout_secs;
    }

    #! Sets the poll interval suggested to modern clients for tasks, in milliseconds
    /** @param interval_ms the interval reported as \c pollIntervalMs in task handles

        @throw MCP-SERVER-ARG-ERROR the interval is not positive
    */
    setModernPollInterval(int interval_ms) {
        if (interval_ms <= 0) {
            throw "MCP-SERVER-ARG-ERROR", "the task poll interval must be positive";
        }
        modernPollInterval = interval_ms;
    }

    #! Returns the poll interval suggested to modern clients for tasks, in milliseconds
    int getModernPollInterval() {
        return modernPollInterval;
    }

    #! Sets the maximum total number of stored modern tasks across all callers
    /** @param max_tasks the maximum total stored modern tasks; must be positive

        @throw MCP-SERVER-ARG-ERROR \a max_tasks is not positive

        @see setMaxTasksPerCaller(), getMaxTasks()

        @since McpServerHandler 1.4
    */
    setMaxTasks(int max_tasks) {
        if (max_tasks <= 0) {
            throw "MCP-SERVER-ARG-ERROR", "the maximum task limit must be positive";
        }
        AutoWriteLock al(rwl);
        maxModernTasks = max_tasks;
    }

    #! Returns the maximum total number of stored modern tasks across all callers
    /** @since McpServerHandler 1.4
    */
    int getMaxTasks() {
        AutoReadLock al(rwl);
        return maxModernTasks;
    }

    #! Sets the maximum number of stored modern tasks per caller (keyed by @ref getTaskOwner())
    /** Limits how many modern tasks a single caller can hold at once so one caller cannot exhaust the shared
        total limit (@ref getMaxTasks()) and prevent other callers from using task mode.

        @param max_tasks the maximum stored modern tasks per caller; must be positive

        @throw MCP-SERVER-ARG-ERROR \a max_tasks is not positive

        @see setMaxTasks(), getMaxTasksPerCaller()

        @since McpServerHandler 1.4
    */
    setMaxTasksPerCaller(int max_tasks) {
        if (max_tasks <= 0) {
            throw "MCP-SERVER-ARG-ERROR", "the per-caller maximum task limit must be positive";
        }
        AutoWriteLock al(rwl);
        maxModernTasksPerCaller = max_tasks;
    }

    #! Returns the maximum number of stored modern tasks per caller
    /** @since McpServerHandler 1.4
    */
    int getMaxTasksPerCaller() {
        AutoReadLock al(rwl);
        return maxModernTasksPerCaller;
    }

    #! Sets the maximum number of stored tasks per legacy MCP session
    /** @param max_tasks the maximum stored tasks per legacy session; must be positive

        @throw MCP-SERVER-ARG-ERROR \a max_tasks is not positive

        @since McpServerHandler 1.4
    */
    setMaxTasksPerSession(int max_tasks) {
        if (max_tasks <= 0) {
            throw "MCP-SERVER-ARG-ERROR", "the per-session maximum task limit must be positive";
        }
        AutoWriteLock al(rwl);
        maxTasksPerSession = max_tasks;
    }

    #! Returns the maximum number of stored tasks per legacy MCP session
    /** @since McpServerHandler 1.4
    */
    int getMaxTasksPerSession() {
        AutoReadLock al(rwl);
        return maxTasksPerSession;
    }

    #! Cleans up expired sessions
    /** @return the number of sessions cleaned up
    */
    int cleanupExpiredSessions() {
        if (!session_timeout_secs) {
            return 0;
        }

        date cutoff = now_us() - seconds(session_timeout_secs);
        list<string> expired;

        {
            AutoReadLock al(rwl);
            foreach string sid in (keys smap) {
                if (smap{sid}.last_activity < cutoff) {
                    expired += sid;
                }
            }
        }

        if (!expired) {
            return 0;
        }

        # Cancel in-progress work for genuinely-expired sessions before removing
        # them.  cancelSessionRequests() acquires the write lock itself and
        # no-ops if the session is gone, so it must run outside the removal
        # write lock.  Re-verify expiry first so a session that became active
        # between the scan and now is left untouched (matching the removal
        # double-check below).
        foreach string sid in (expired) {
            bool still_expired;
            {
                AutoReadLock al(rwl);
                still_expired = smap{sid} && smap{sid}.last_activity < cutoff;
            }
            if (still_expired) {
                cancelSessionRequests(sid, "session expired");
            }
        }

        AutoWriteLock al(rwl);
        foreach string sid in (expired) {
            # double-check in case session was updated between locks
            if (smap{sid} && smap{sid}.last_activity < cutoff) {
                # close all connections
                map $1.stop(), smap{sid}.ssemap.iterator();
                remove smap{sid};
                remove sidmap{sid};
            }
        }
        return expired.size();
    }

    #! Returns the number of active sessions
    int getSessionCount() {
        AutoReadLock al(rwl);
        return smap.size();
    }

    #! Returns information about active sessions (for debugging/monitoring)
    list<hash<auto>> getSessionInfo() {
        AutoReadLock al(rwl);
        return map (
            "session": $1.session,
            "last_activity": $1.last_activity,
            "connection_count": $1.ssemap.size(),
        ), smap.iterator();
    }

    #! Returns the heartbeat message to send as a keep-alive
    /** Uses the default SSE comment format (":hb") which is properly ignored by SSE
        parsers, rather than a JSON-RPC ping which would require SSE-formatted encoding.
    */

    #! Called while holding the write lock to register the new connection
    private registerNewConnectionIntern(string cid, ServerSentEventConnection conn) {
        ServerSentEventHandler::registerNewConnectionIntern(cid, conn);
        if (conn instanceof McpSubscriptionStream) {
            McpSubscriptionStream stream = cast<McpSubscriptionStream>(conn);
            submap{get_object_unique_hash(stream)} = stream;
            return;
        }
        # Safety net: a subscription stream is claimed in createConnectionIntern(), so a
        # still-pending entry here means the connection-creation seam was bypassed and
        # this stream can never acknowledge or deliver anything.  Fail loudly rather than
        # leaving the client waiting forever on an acknowledgment that will not come.
        if (pending_subs{conn.cx.id.toString()}) {
            remove pending_subs{conn.cx.id.toString()};
            throw "MCP-SUBSCRIPTION-ERROR", sprintf("connection %y for a subscriptions/listen "
                "request was created as %y instead of an McpSubscriptionStream; a subclass "
                "must not intercept McpServerHandler::createConnectionIntern()", cid,
                conn.className());
        }
        McpServerConnection mcp_conn = cast<McpServerConnection>(conn);
        smap{mcp_conn.getSession()}.ssemap{get_object_unique_hash(mcp_conn)} = mcp_conn;
    }

    #! Called while holding the write lock to remove a terminated connection
    /** Unregisters the connection from the MCP-specific maps that
        @ref registerNewConnectionIntern() populates — the modern subscription map
        and the session's SSE map — and then delegates to the base implementation.

        This bookkeeping lives here rather than in
        @ref ServerSentEventHandler::ServerSentEventHandler::deregisterConnectionImpl() deliberately.  That
        method is the documented "called when the connection terminates" hook whose
        base implementation does nothing, so a subclass is invited to override it —
        and an override that declares a narrower parameter type becomes a separate
        Qore variant that is selected at runtime for the subclass's own connection
        objects, silently bypassing this cleanup.  The maps would then grow without
        bound and every broadcast would iterate closed streams.  The registration
        side already uses this pattern; the two are now symmetric.

        @param cid the SSE connection ID

        @return the removed connection, or @ref nothing if it was not registered
    */
    private *ServerSentEventConnection removeConnectionLocked(string cid) {
        *ServerSentEventConnection conn = ServerSentEventHandler::removeConnectionLocked(cid);
        if (!conn) {
            return;
        }
        if (conn instanceof McpSubscriptionStream) {
            remove submap{get_object_unique_hash(conn)};
        } else if (conn instanceof McpServerConnection) {
            McpServerConnection mcp_conn = cast<McpServerConnection>(conn);
            remove smap{mcp_conn.getSession()}.ssemap{get_object_unique_hash(mcp_conn)};
        }
        return conn;
    }

    #! Called when an SSE connection terminates; logs the event
    /** @note the mandatory unregistration is done in @ref removeConnectionLocked(); a
        subclass may override this method freely without chaining to it.
    */
    deregisterConnectionImpl(ServerSentEventConnection conn) {
        if (conn instanceof McpSubscriptionStream) {
            info("subscription stream %y closed",
                cast<McpSubscriptionStream>(conn).getSubscriptionId());
        } else if (conn instanceof McpServerConnection) {
            # the legacy session ID is a bearer value: it is not logged (qore#9192)
            info("SSE connection closed for a legacy session");
        }
    }

    private static bool clientAcceptsSse(hash<auto> hdr) {
        # a list field: the values of several field lines are joined
        *string astr = http_get_list_field(hdr, "accept");
        hash<auto> aih;
        if (!astr.val()) {
            # http://www.w3.org/Protocols/rfc2616/rfc2616-sec14.html: If no Accept header field is present, then
            # it is assumed that the client accepts all media types
            return True;
        }

        # a value that is not valid in its encoding (request data) names no media type, and the substitution below
        # cannot remove its parameters (qore#6553)
        if (!astr.isEncodingValid()) {
            return False;
        }
        do {
            astr =~ s/;[^,]*//;
        } while (astr.rfind(";") != -1);
        astr =~ s/ +//g;
        map aih.$1 = True, astr.split(",");
        return aih{MimeTypeSse} || aih."*/*";
    }

    private hash<auto> toolsList(hash<auto> cx, *hash<auto> params) {
        return {
            "tools": getToolList(cx),
        };
    }

    #! Returns the input schema advertised for a tool
    /** Both \c tools/list and the \c Mcp-Param-* header validation go through this method, so
        that the server validates against exactly the schema the client was given.
        Reimplement in subclasses that decorate or compute a tool's schema — for example to add
        \c x-mcp-header annotations.

        @param cx the request context
        @param info the registered tool

        @return the tool's \c inputSchema
    */
    *hash<auto> getToolInputSchema(hash<auto> cx, hash<McpToolInfo> info) {
        return info.input;
    }

    private *list<hash<auto>> getToolList(hash<auto> cx) {
        list<hash<auto>> rv = ();
        bool ui_client = clientSupportsUi(cx);
        # return tools in a deterministic order so that clients can cache the list and so that
        # LLM prompt caches see a stable prefix
        foreach string name in (sort(keys tmap)) {
            hash<McpToolInfo> tool = tmap{name};
            if (tool.ui && !ui_client && !toolIsVisibleToModel(tool)) {
                # an app-only tool exists to be called by the user interface; a client that
                # cannot render one has no way to reach it, so do not offer it at all
                continue;
            }
            hash<auto!> info = {
                "name": tool.name,
                "description": tool.description,
                "inputSchema": getToolInputSchema(cx, tool),
            };
            if (tool.extra.execution) {
                info.execution = tool.extra.execution;
            }
            # only clients that negotiated the extension get its metadata
            if (tool.ui && ui_client) {
                info._meta = (info._meta ?? {}) + {"ui": getToolUiMeta(cx, tool)};
            }
            push rv, info;
        }
        return rv;
    }

    #! Returns the MCP Apps metadata advertised for a tool in \c tools/list
    /** Reimplement in subclasses that compute a tool's user interface per request — for
        example to point at different interfaces for different tenants.

        @param cx the request context
        @param info the registered tool

        @return the tool's \c _meta.ui member
    */
    hash<auto> getToolUiMeta(hash<auto> cx, hash<McpToolInfo> info) {
        hash<auto!> rv = {
            "resourceUri": info.ui.resourceUri,
        };
        # visibility defaults to ("model", "app"); send it explicitly so that a host does not
        # have to know the default to route app-initiated calls
        rv.visibility = info.ui.visibility ?? McpUiDefaultVisibility;
        return rv;
    }

    #! Returns @ref True if the model may see and call the given tool
    private bool toolIsVisibleToModel(hash<McpToolInfo> info) {
        return inlist(McpUiVisibility::Model, info.ui.visibility ?? McpUiDefaultVisibility);
    }

    #! Returns an error raised by application code as the client gets it
    /** Called for every exception that application code raises and that the handler reports to the client: from a
        tool (as an \c isError tool result, or as the error of a task in task mode), a resource reader and a prompt
        handler (as a JSON-RPC error response); the handler's own errors, such as an unknown tool, and the exceptions
        that suspend a request for client input or are protocol errors (@ref InputRequiredException,
        @ref ProtocolErrorCodes) are not passed to it.  The description and the argument of an exception can hold
        sensitive data, for example a URL with user information, a token that a server echoed or the names of internal
        hosts, and the client passes them on to a model.

        The default implementation keeps the error code (\c err) and replaces the description with
        @ref ToolErrorMaskedDesc; the argument is removed, except an integer argument, which is the JSON-RPC error
        code of the response.  The whole exception, masked as with
        @ref HttpServer::http_get_masked_exception_string() "http_get_masked_exception_string()", is in the log of
        the handler.

        An application reimplements it to return more detail, for example the description of its own errors.  Only
        the \c err, \c desc and \c arg members of the hash returned are used; an exception raised by this method is
        logged and the default masked error is given to the client.

        @par Example:
        @code{.py}
hash<ExceptionInfo> formatToolError(hash<ExceptionInfo> ex) {
    # the errors of the application's own validation are meant for the client
    if (ex.err == "MY-APP-ARG-ERROR") {
        return ex;
    }
    return McpServerHandler::formatToolError(ex);
}
        @endcode

        @param ex the exception that the application code raised

        @return the exception as the client gets it

        @see @ref mcpserverhandler_tool_errors
    */
    hash<ExceptionInfo> formatToolError(hash<ExceptionInfo> ex) {
        hash<ExceptionInfo> rv = ex;
        rv.desc = ToolErrorMaskedDesc;
        if (rv.arg.typeCode() != NT_INT) {
            remove rv.arg;
        }
        return rv;
    }

    #! Returns the \c err, \c desc and \c arg of an error of application code as the client gets it; fails closed
    private:internal hash<auto> getClientError(hash<ExceptionInfo> ex) {
        try {
            hash<ExceptionInfo> rv = formatToolError(ex);
            return {
                "err": rv.err,
                "desc": rv.desc,
                "arg": rv.arg,
            };
        } catch (hash<ExceptionInfo> ex1) {
            error("formatToolError() failed; the error is masked: %s", http_get_masked_exception_string(ex1));
            return {
                "err": ex.err,
                "desc": ToolErrorMaskedDesc,
            };
        }
    }

    #! Logs an exception that application code raised and raises it again as the client gets it
    /** An exception that suspends the request for client input (@ref InputRequiredException) or that is a protocol
        error (@ref ProtocolErrorCodes) is raised again unchanged; any other is logged, masked as with
        @ref HttpServer::http_get_masked_exception_string() "http_get_masked_exception_string()", and raised again
        as @ref formatToolError() gives it (qore#9312)

        The error is logged once: a request that logs the errors of the handler itself
        (@ref enterClientErrorScope()) does not log it again

        @param ex the exception that the application code raised
        @param what what failed, for the log line \c "Error <what>: <exception>"; the arguments of a call are given
        by their shape only (@ref HttpServer::http_get_value_summary() "http_get_value_summary()"), as they can hold
        a credential (qore#9192)
    */
    private:internal nothing throwClientError(hash<ExceptionInfo> ex, string what) {
        if (ex.err == InputRequiredException || inlist(ex.err, ProtocolErrorCodes)) {
            throw ex.err, ex.desc, ex.arg;
        }
        error("Error %s: %s", what, http_get_masked_exception_string(ex));
        # the description of a REST error response becomes its summary before formatToolError() sees it, as an
        # application can give the description to the client without the argument that the summary needs
        *string summary = McpServerHandler::getRestResponseSummary(ex);
        if (summary) {
            ex.desc = summary;
            McpServerHandler::setOwnSummary(summary);
        }
        hash<auto> cex = getClientError(ex);
        string tid = gettid().toString();
        if (logged_client_errors.hasKey(tid)) {
            # a mark that exists says that the error was logged, whatever its code is: an error without a code is
            # marked too (qore#9390)
            logged_client_errors{tid} = {"err": cex.err};
        }
        throw cex.err, cex.desc, cex.arg;
    }

    #! Starts the scope of a request on the current thread in which throwClientError() notes the error that it logged
    /** @return the state of the enclosing scope on this thread, for @ref exitClientErrorScope()
    */
    private:internal hash<auto> enterClientErrorScope() {
        string tid = gettid().toString();
        hash<auto> outer = {
            "tid": tid,
            "active": logged_client_errors.hasKey(tid),
            "mark": logged_client_errors{tid},
        };
        logged_client_errors{tid} = NOTHING;
        return outer;
    }

    #! Ends a scope that @ref enterClientErrorScope() started, and restores the enclosing one
    private:internal nothing exitClientErrorScope(hash<auto> outer) {
        McpServerHandler::clearOwnSummary();
        if (outer.active) {
            logged_client_errors{outer.tid} = outer.mark;
        } else {
            remove logged_client_errors{outer.tid};
        }
    }

    #! Notes the summary of a REST error response that throwClientError() made, for the current thread
    private:internal static nothing setOwnSummary(string summary) {
        AutoLock al(own_summaries_m);
        own_summaries{gettid().toString()} = summary;
    }

    #! Forgets the summary that setOwnSummary() noted for the current thread
    private:internal static nothing clearOwnSummary() {
        defer_thread_cancel(sub () {
            AutoLock al(own_summaries_m);
            remove own_summaries{gettid().toString()};
        });
    }

    #! Returns @ref True if the text is the summary that throwClientError() made on the current thread
    /** The text is compared with the summary itself, not recognized by its form, so text from upstream cannot take
        its place
    */
    private:internal static bool isOwnSummary(string text) {
        AutoLock al(own_summaries_m);
        return own_summaries{gettid().toString()} === text;
    }

    #! Returns @ref True if the error is the client form of an error that throwClientError() logged in the scope
    private:internal bool clientErrorLogged(hash<auto> scope, hash<ExceptionInfo> ex) {
        # the scope has a mark only if throwClientError() logged an error in it; the mark holds the error code, which
        # can be nothing (qore#9390)
        *hash<auto> mark = logged_client_errors{scope.tid};
        return exists mark && mark.err === ex.err;
    }

    private *hash<auto> toolsCall(hash<auto> cx, *hash<auto> params) {
        # an error of the tool is logged where it is raised, with the shape of the arguments (see makeToolCall())
        hash<auto> scope = enterClientErrorScope();
        on_exit exitClientErrorScope(scope);
        try {
            return toolsCallIntern(cx, params);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == InputRequiredException) {
                return makeInputRequiredResult(cx, "tools/call", params, ex.arg);
            }
            # a missing client capability is a protocol error, not a tool error: it must reach
            # the client as a JSON-RPC error so that it can declare the capability and retry.
            # A rejected task augmentation and a missing session are protocol errors for the
            # same reason: the tool never ran, and a client that asked for a task cannot read
            # an isError result as an answer to the request it actually made
            # every exception text that the client gets is masked and bounded (qore#9390)
            if (inlist(ex.err, ProtocolErrorCodes)) {
                # the client gets a new exception: the original, with its location, is in the server log
                logClientError("tools/call", params.name, ex);
                McpServerHandler::throwForClient(ex);
            }
            # only the shape of the arguments: they are data that can hold a credential (qore#9192); an error of the
            # tool that makeToolCall() logged is not logged again
            if (!clientErrorLogged(scope, ex)) {
                error("Error executing tool %y with arguments %s: %s", http_mask_value(params.name),
                    http_get_value_summary(params.arguments), http_get_masked_exception_string(ex));
            }
            # an error of the tool is as formatToolError() gives it (see makeToolCall())
            return {
                "content": ({
                    "type": "text",
                    "text": make_json(McpServerHandler::getSafeClientError(ex)),
                },),
                "isError": True,
            };
        }
    }

    private hash<auto> resourcesList(hash<auto> cx, *hash<auto> params) {
        return {
            "resources": getResourceList(cx),
        };
    }

    private *list<hash<auto>> getResourceList(hash<auto> cx) {
        return map (
            "uri": $1.uri,
            "name": $1.name,
            "description": $1.description,
            "mimeType": $1.mimeType,
        ), rmap.iterator();
    }

    private *hash<auto> resourcesRead(hash<auto> cx, *hash<auto> params) {
        # an error of the reader is logged where it is raised (see resourcesReadIntern()), and not again here
        hash<auto> scope = enterClientErrorScope();
        on_exit exitClientErrorScope(scope);
        try {
            # tracked so that a cancel of the session's requests reaches it too
            *string active_rid = beginActiveRequest(cx);
            on_exit endActiveRequest(cx, active_rid);
            McpCallContextHelper mcch = enterCallContext(makeRequestCallContext(cx, "resources/read", params),
                getRequestCancelScope(cx));
            return resourcesReadIntern(cx, params);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == InputRequiredException) {
                return makeInputRequiredResult(cx, "resources/read", params, ex.arg);
            }
            # the JSON-RPC error that the client gets gives the error code, the description and the argument of the
            # exception: a reader's upstream HTTP error has the response body and headers there, so they are masked
            # and bounded; an integer argument is the JSON-RPC error code (qore#9390).  The client gets a new
            # exception: the original, with its location, is in the server log, logged once (qore#9312)
            if (!clientErrorLogged(scope, ex)) {
                logClientError("resources/read", params.uri, ex);
            }
            McpServerHandler::throwForClient(ex);
        }
    }

    #! Builds the call context for a non-tool request that may use MRTR
    /** Tool calls build a richer context in \c toolsCallIntern(); prompt and resource handlers
        get this one so that they can call
        @ref McpServerHandler::McpServerHandler::requestInput() "requestInput()" too.
    */
    private hash<McpToolCallContext> makeRequestCallContext(hash<auto> cx, string method,
            *hash<auto> params) {
        hash<auto> mrtr = cx.mcp_modern ? getMrtrRetryContext(cx, method, params) : {};
        return <McpToolCallContext>{
            "name": method,
            "description": method,
            "sid": cx.mcp_session,
            "arguments": params,
            "cx": cx,
            "handler": self,
            "inputResponses": mrtr.inputResponses,
            "requestState": mrtr.requestState,
        };
    }

    private *hash<auto> resourcesReadIntern(hash<auto> cx, *hash<auto> params) {
        *hash<McpResourceInfo> info = rmap{params.uri};
        if (!info) {
            # modern servers report an unknown resource with the JSON-RPC standard "invalid
            # params" code; earlier revisions used -32002, which is now reserved
            throw "MCP-SERVER-ARG-ERROR", sprintf("Resource %y is unknown; known resources: %y", params.uri,
                keys rmap), cx.mcp_modern ? JRE_InvalidParams : MCP_Err_LegacyResourceNotFound;
        }
        if (!info.reader) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("Resource %y does not have a reader defined", params.uri);
        }
        auto content;
        try {
            # the reader of a restricted Program gets the request without its credentials (qore#7303)
            content = info.reader(getContextForCode(info.reader, cx), params.uri);
        } catch (hash<ExceptionInfo> ex) {
            # the client gets the error as formatToolError() gives it (qore#9312)
            throwClientError(ex, sprintf("reading resource %y", http_mask_value(params.uri)));
        }
        # handle different content types
        # NOTE: hash<auto!> — the members below are all strings, so a plain hash<auto> would
        # narrow to hash<string, string> and reject the _meta hash added further down
        hash<auto!> result;
        if (content.typeCode() == NT_BINARY) {
            result = {
                "uri": params.uri,
                "mimeType": info.mimeType,
                "blob": content.toBase64(),
            };
        } else {
            result = {
                "uri": params.uri,
                "mimeType": info.mimeType,
                "text": content.typeCode() == NT_STRING ? content : make_json(content),
            };
        }
        # an MCP Apps user interface resource carries its Content Security Policy and
        # permission requests on the content entry, not on the resources/list entry, because
        # the host builds the sandbox from what it is about to render
        if (info.ui) {
            result._meta = {"ui": stripUnsetUiMembers(info.ui)};
        }
        return {
            "contents": (result,),
        };
    }

    #! Drops unset members from MCP Apps resource metadata before it goes on the wire
    /** A hashdecl always has every member present, so serializing it directly would send
        \c null for each option the server did not set.  The extension gives every omitted
        member a secure default, so an explicit \c null is at best noise and at worst read as
        an empty allowlist.

        @note only members holding @ref nothing are dropped.  An <i>empty</i> hash is
        meaningful in this metadata — the extension uses one as the presence marker for each
        requested browser capability (\c "permissions": \c {"camera": {}}) — so pruning empty
        hashes would silently drop the permission requests.
    */
    private static hash<auto> stripUnsetUiMembers(hash<auto> ui) {
        hash<auto!> rv = {};
        foreach hash<auto> i in (ui.pairIterator()) {
            if (!exists i.value) {
                continue;
            }
            rv{i.key} = i.value.typeCode() == NT_HASH ? stripUnsetUiMembers(i.value) : i.value;
        }
        return rv;
    }

    private hash<auto> promptsList(hash<auto> cx, *hash<auto> params) {
        return {
            "prompts": getPromptList(cx),
        };
    }

    private *list<hash<auto>> getPromptList(hash<auto> cx) {
        return map (
            "name": $1.name,
            "description": $1.description,
            "arguments": $1.arguments,
        ), pmap.iterator();
    }

    private *hash<auto> promptsGet(hash<auto> cx, *hash<auto> params) {
        # an error of the prompt handler is logged where it is raised, with the shape of the arguments (see
        # promptsGetIntern())
        hash<auto> scope = enterClientErrorScope();
        on_exit exitClientErrorScope(scope);
        try {
            # tracked so that a cancel of the session's requests reaches it too
            *string active_rid = beginActiveRequest(cx);
            on_exit endActiveRequest(cx, active_rid);
            McpCallContextHelper mcch = enterCallContext(makeRequestCallContext(cx, "prompts/get", params),
                getRequestCancelScope(cx));
            return promptsGetIntern(cx, params);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == InputRequiredException) {
                return makeInputRequiredResult(cx, "prompts/get", params, ex.arg);
            }
            # every exception text that the client gets is masked and bounded (qore#9390)
            if (ex.err == "MCP-CAPABILITY-ERROR" || ex.err == "MCP-REQUEST-STATE-ERROR") {
                # the client gets a new exception: the original, with its location, is in the server log
                logClientError("prompts/get", params.name, ex);
                McpServerHandler::throwForClient(ex);
            }
            # only the shape of the arguments: they are data that can hold a credential (qore#9192); an error of the
            # prompt handler that promptsGetIntern() logged is not logged again
            if (!clientErrorLogged(scope, ex)) {
                error("Error getting prompt %y with arguments %s: %s", http_mask_value(params.name),
                    http_get_value_summary(params.arguments), http_get_masked_exception_string(ex));
            }
            # an error of the prompt handler is as formatToolError() gives it (see promptsGetIntern()), and every
            # exception text that the client gets is then masked and bounded (qore#9390)
            hash<auto> ce = McpServerHandler::getSafeClientError(ex);
            throw "MCP-PROMPT-ERROR", sprintf("%s: %s", ce.err, ce.desc);
        }
    }

    private *hash<auto> promptsGetIntern(hash<auto> cx, *hash<auto> params) {
        *hash<McpPromptInfo> info = pmap{params.name};
        if (!info) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("Prompt %y is unknown; known prompts: %y", params.name,
                keys pmap);
        }
        list<hash<auto>> messages;
        if (info.handler) {
            # the handler of a restricted Program gets the request without its credentials (qore#7303)
            try {
                messages = info.handler(getContextForCode(info.handler, cx), params.arguments);
            } catch (hash<ExceptionInfo> ex) {
                # the client gets the error as formatToolError() gives it (qore#9312)
                throwClientError(ex, sprintf("getting prompt %y with arguments %s", http_mask_value(params.name),
                    http_get_value_summary(params.arguments)));
            }
        } else {
            # default: return a simple user message with the prompt description
            messages = ({
                "role": "user",
                "content": {
                    "type": "text",
                    "text": info.description,
                },
            },);
        }
        return {
            "description": info.description,
            "messages": messages,
        };
    }

    private hash<auto> initialize(hash<auto> cx, *hash<auto> params) {
        if (params.protocolVersion.typeCode() != NT_STRING) {
            throw "MCP-SERVER-ARG-ERROR", "Missing or invalid protocolVersion";
        }
        hash<auto> rv = ServerInfo + {"serverInfo": getServerInfo()};
        # only a legacy version can be negotiated here: a client that sends "initialize" is by
        # definition speaking a handshake-based revision.  A client asking for a modern version
        # is answered with the newest legacy version so that it can either continue in legacy
        # mode or switch to per-request metadata.
        if (McpLegacyVersions{params.protocolVersion}) {
            rv.protocolVersion = params.protocolVersion;
        }
        if (instructions.val()) {
            rv.instructions = instructions;
        }
        # Create a session for streamable HTTP clients that don't have one yet;
        # stored for the request in this thread so handleRequest() can include it in response headers
        # (cx is copied by JsonRpcHandler::callMethod so changes don't propagate back)
        if (!cx.mcp_session.val()) {
            # the owner of the session is the identity of the request that opens it (qore#9327); it is taken
            # before the session is created, so that an exception from the hook creates no session
            *string owner = getSessionOwner(cx);
            cx.mcp_session = getSessionId(cx.hdr);
            bindSessionOwner(cx.mcp_session, owner);
            _mcp_init_session = cx.mcp_session;
        }
        # Store client capabilities if we have a session
        if (cx.mcp_session.val() && params.capabilities) {
            AutoWriteLock al(rwl);
            if (smap{cx.mcp_session}) {
                smap{cx.mcp_session}.clientCapabilities = params.capabilities;
            }
        }
        return rv;
    }

    *hash<auto> initialized(hash<auto> cx, *hash<auto> params) {
    }

    #! Handles \c server/discover requests
    /** Reports the protocol versions this server supports, its capabilities, and its identity
        in a single request, so that a client can select a version up front instead of
        discovering it from an
        \c UnsupportedProtocolVersionError.

        Servers must implement this method; it is also the backward-compatibility probe a
        dual-era client uses on transports that have no per-request status code.

        @param cx the context hash
        @param params the request parameters (none beyond the standard \c _meta)

        @return the \c DiscoverResult hash
    */
    private hash<auto> serverDiscover(hash<auto> cx, *hash<auto> params) {
        hash<auto!> rv = {
            "supportedVersions": getSupportedVersions(),
            "capabilities": getDiscoverCapabilities(cx),
        };
        if (instructions.val()) {
            rv.instructions = instructions;
        }
        return rv;
    }

    #! Returns the capabilities reported by \c server/discover
    /** Reimplement in subclasses to advertise additional capabilities or extensions.

        @param cx the context hash

        @return the capability hash
    */
    hash<auto> getDiscoverCapabilities(hash<auto> cx) {
        hash<auto> rv = ModernCapabilities;
        # only advertise MCP Apps when this server actually ships a user interface: a client
        # that sees the extension will look for ui:// resources that would not be there
        if (hasUiResources()) {
            rv.extensions += {
                MCP_ExtensionUi: {
                    "mimeTypes": (MCP_UiMimeType,),
                },
            };
        }
        return rv;
    }

    #! Handles a \c subscriptions/listen request by opening a long-lived SSE response stream
    /** The response to \c subscriptions/listen is itself an SSE stream that stays open and
        delivers the change notifications the client opted in to.  Returning a response with
        \c Content-Type: \c text/event-stream hands the connection to the async I/O
        controller, which then calls @ref getConnectionImpl() to create the stream object.
    */
    private hash<HttpResponseInfo> handleSubscriptionsListen(hash<auto> cx, hash<auto> hdr,
            *data b, hash<auto> req) {
        if (!exists req.id) {
            return makeMcpErrorResponse(400, NOTHING, JRE_InvalidRequest,
                "subscriptions/listen must be sent as a request, not as a notification");
        }
        if (!clientAcceptsSse(hdr)) {
            return makeMcpErrorResponse(400, req.id, JRE_InvalidRequest,
                sprintf("subscriptions/listen requires a client that accepts %y responses",
                    MimeTypeSse));
        }
        # the subscription ID is the JSON-RPC ID of the request that opened the stream
        {
            AutoWriteLock al(rwl);
            pending_subs{cx.id.toString()} = {
                "id": req.id,
                "notifications": negotiateSubscriptionFilter(req.params.notifications),
                # the context of the request that opens the stream: its tasks notifications are those of the tasks
                # that this request may access
                "cx": cx,
            };
        }
        hash<HttpResponseInfo> rv = ServerSentEventHandler::handleRequest(cx, hdr, b);
        if (rv.hdr."Content-Type" != MimeTypeSse) {
            # the stream will not be established, so getConnectionImpl() will never claim it
            AutoWriteLock al(rwl);
            remove pending_subs{cx.id.toString()};
        }
        return rv;
    }

    #! JSON-RPC entry point for the @ref ModernOnlyMethods "modern-only" methods
    /** Modern requests for \c subscriptions/listen are intercepted in @ref handleRequest() and
        answered with an SSE response stream, so dispatch only reaches this method for a legacy
        request — for which the method genuinely does not exist.
    */
    private hash<auto> subscriptionsListen(hash<auto> cx, *hash<auto> params) {
        checkModernOnlyMethod(cx, "subscriptions/listen");
        throw "MCP-SUBSCRIPTION-ERROR", "subscriptions/listen requires a response stream, "
            "which could not be established for this request", JRE_InvalidRequest;
    }

    #! Throws method-not-found if a @ref ModernOnlyMethods "modern-only" method is called by a
    #! client using a handshake-based protocol version
    private checkModernOnlyMethod(hash<auto> cx, string method) {
        if (cx.mcp_modern || !ModernOnlyMethods{method}) {
            return;
        }
        throw "MCP-SERVER-ARG-ERROR", sprintf("method %y was introduced in MCP protocol "
            "version %s and is not available to clients using handshake-based protocol "
            "versions", method, MCP_Version_Latest), JRE_MethodNotFound;
    }

    #! Returns the subset of a requested notification filter that this server will honor
    /** The acknowledgment sent to the client reflects this subset; notification types the
        server does not support are omitted, and the client is expected to handle their
        absence gracefully.

        @param requested the \c notifications member of the \c subscriptions/listen request

        @return the negotiated filter
    */
    private hash<auto> negotiateSubscriptionFilter(auto requested) {
        hash<auto!> rv = {};
        if (requested.typeCode() != NT_HASH) {
            return rv;
        }
        foreach string key in (("toolsListChanged", "promptsListChanged",
                "resourcesListChanged", "tasksStatus")) {
            if (requested{key} === True) {
                rv{key} = True;
            }
        }
        if (requested.resourceSubscriptions.typeCode() == NT_LIST) {
            # only honor subscriptions for resources this server actually serves
            list<string> uris = ();
            foreach auto uri in (requested.resourceSubscriptions) {
                if (uri.typeCode() == NT_STRING && rmap{uri}) {
                    uris += uri;
                }
            }
            if (uris) {
                rv.resourceSubscriptions = uris;
            }
        }
        return rv;
    }

    #! Delivers a notification to every modern subscription stream that opted in to it
    /** @param type the notification filter key (e.g. \c "toolsListChanged"); the JSON-RPC
            method is derived from it by
            @ref McpSubscriptionStream::NotificationMethodMap "NotificationMethodMap"
        @param params the notification parameters
        @param uri for resource updates, the URI that changed
    */
    private notifySubscribers(string type, *hash<auto> params, *string uri) {
        list<McpSubscriptionStream> streams;
        {
            McpHandlerReadLockHelper al(rwl);
            streams = map $1, submap.iterator();
        }
        foreach McpSubscriptionStream stream in (streams) {
            try {
                stream.notify(type, params, uri);
            } catch (hash<ExceptionInfo> ex) {
                error("error delivering %y to subscription %y: %s", type,
                    stream.getSubscriptionId(), http_get_masked_exception_string(ex));
            }
        }
    }

    #! Closes every modern subscription stream gracefully
    /** Sends the empty \c subscriptions/listen response on each stream before closing it, so
        that clients can distinguish an orderly shutdown from an abrupt transport drop.
    */
    closeSubscriptions() {
        list<McpSubscriptionStream> streams;
        {
            AutoWriteLock al(rwl);
            streams = map $1, submap.iterator();
            submap = {};
        }
        foreach McpSubscriptionStream stream in (streams) {
            try {
                stream.closeGracefully();
            } catch (hash<ExceptionInfo> ex) {
                error("error closing subscription %y: %s", stream.getSubscriptionId(),
                    http_get_masked_exception_string(ex));
            }
        }
    }

    #! Returns the number of active modern subscription streams
    int getSubscriptionCount() {
        McpHandlerReadLockHelper al(rwl);
        return submap.size();
    }

    hash<auto> ping(hash<auto> cx, *hash<auto> params) {
        return {};
    }

    #! Handle completion/complete requests for autocompletion
    /** @param cx the context hash
        @param params the completion parameters including:
            - ref: hash with type (ref/prompt or ref/resource) and name/uri
            - argument: hash with name and value for the argument being completed
        @return hash with completion results including values array
    */
    private hash<auto> completionComplete(hash<auto> cx, *hash<auto> params) {
        try {
            return completionCompleteIntern(cx, params);
        } catch (hash<ExceptionInfo> ex) {
            # only the shape of the value: it is data that can hold a credential (qore#9192)
            *hash<auto> argument = params.argument.typeCode() == NT_HASH ? params.argument : NOTHING;
            error("Error in completion/complete of argument %y with value %s: %s",
                http_mask_value(argument.name), http_get_value_summary(argument.value),
                http_get_masked_exception_string(ex));
            return {
                "completion": {
                    "values": (),
                    "hasMore": False,
                },
            };
        }
    }

    #! Internal completion handler - can be overridden by subclasses
    private hash<auto> completionCompleteIntern(hash<auto> cx, *hash<auto> params) {
        *hash<auto> ref = params."ref";
        if (!ref) {
            throw "MCP-SERVER-ARG-ERROR", "Missing 'ref' parameter in completion request";
        }

        list<string> values = ();
        int total;
        bool hasMore = False;

        if (ref.type == McpCompletionRefType::Prompt) {
            # Complete prompt argument
            *hash<McpPromptInfo> info = pmap{ref.name};
            if (info && info.arguments) {
                # Find matching argument names
                string prefix = params.argument.value ?? "";
                foreach hash<auto> arg in (info.arguments) {
                    if (arg.name.find(prefix) == 0) {
                        values += arg.name;
                    }
                }
            }
        } else if (ref.type == McpCompletionRefType::Resource) {
            # Complete resource URI
            string prefix = params.argument.value ?? "";
            foreach string uri in (keys rmap) {
                if (uri.find(prefix) == 0) {
                    values += uri;
                }
            }
        }

        # Limit to 100 values as per spec
        if (values.size() > 100) {
            total = values.size();
            values = values[0..99];
            hasMore = True;
        }

        return {
            "completion": {
                "values": values,
                "total": total,
                "hasMore": hasMore,
            },
        };
    }

    #! Send a log message to connected clients
    /** @param level the log level (debug, info, notice, warning, error, critical, alert, emergency)
        @param logger optional logger name
        @param data the log message data
    */
    sendLogMessage(string level, *string logger, auto data) {
        hash<auto> params = {
            "level": level,
            "data": data,
        };
        if (logger.val()) {
            params.logger = logger;
        }
        # Collect connections under read lock to avoid lock upgrade deadlocks
        list<McpServerConnection> conns;
        {
            AutoReadLock al(rwl);
            foreach string sid in (keys smap) {
                if (*McpServerConnection conn = smap{sid}.ssemap.firstValue()) {
                    conns += conn;
                }
            }
        }
        foreach McpServerConnection conn in (conns) {
            conn.sendNotification("notifications/message", params);
        }
    }

    #! Handle logging/setLevel requests
    private *hash<auto> loggingSetLevel(hash<auto> cx, *hash<auto> params) {
        # This is a notification from the client about desired log level
        # The server can use this to filter what log messages to send
        # params.level contains the desired level
        return;
    }

    #! Returns the context of the tool call, resource read or prompt request that is current in this thread, if any
    /** Restricted code (see @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()"; it fails
        closed) gets the request context (\c cx) without the credentials of the request, as the code of a restricted
        %Program that the handler calls gets it (see @ref mcpserverhandler_credentials), and the call context without
        the handler (\c handler): the handler is the server's object, whose public methods and members (such as its
        authenticator) restricted code must not reach.  Its \c requestState and \c inputResponses are given only
        when they hold no object or code.  The session (\c sid), the name and the arguments of the call are given as
        they are.  Restricted code therefore cannot call
        @ref McpServerHandler::McpServerHandler::requestInput() "requestInput()" through the call context; the static
        methods that act on the current call, such as isCallCancelled(), work for it as for trusted code.

        @return the context of the current call, or @ref nothing if no call is current in this thread
    */
    static *hash<McpToolCallContext> getToolCallContext() {
        *hash<McpToolCallContext> ctx = McpCallContextHelper::get();
        # restricted code gets the request without its credentials and not the handler (qore#7303)
        if (ctx && McpServerHandler::callerIsRestricted()) {
            ctx.cx = ctx.handler
                ? ctx.handler.getRestrictedCallContext(ctx.cx)
                : AbstractStreamRequest::filterRequest(ctx.cx, ctx.cx.hdr ?? {}, <HttpRequestFilterOptions>{
                    # the session is given only as mcp_session and sid, as by the handler (getDispatchWithheldHeaders())
                    "platform_headers": (McpSessionHeader,),
                }).cx;
            remove ctx.handler;
            foreach string key in ("requestState", "inputResponses") {
                if (AbstractHttpRequestHandler::holdsObjectOrCode(ctx{key})) {
                    remove ctx{key};
                }
            }
        }
        return ctx;
    }

    #! Returns @ref True if the calling code is restricted; fails closed
    private:internal static bool callerIsRestricted() {
        try {
            return SandboxManager::isRestricted();
        } catch (hash<ExceptionInfo> ex) {
            return True;
        }
    }

    #! Returns the request context of a call for restricted code: without the credentials of the request
    private:internal hash<auto> getRestrictedCallContext(hash<auto> cx) {
        return filterRequestForCode(cx, cx.hdr ?? {}).cx;
    }

    #! Returns the request header fields that the code of a restricted %Program that the handler calls does not get:
    #! the session ID field (\c Mcp-Session-Id) (qore#7303)
    /** The session of the call is given in the \c mcp_session key of the request context and in the \c sid of the
        call context (@ref McpToolCallContext); a subclass that withholds more fields returns them with this one

        @return the request header fields that the code of a restricted %Program does not get

        @see @ref HttpServer::AbstractHttpRequestHandler::filterRequestForCode() "filterRequestForCode()"
    */
    private *list<string> getDispatchWithheldHeaders() {
        return (McpSessionHeader,);
    }

    #! Returns the tool that a call of the request names
    /** The handler looks up the tool of a call with this method: for a \c tools/call request, and when a task that
        waited for input runs again (with the request context of the request that created the task); the default
        returns the registered tool of the name.  A subclass can reimplement it to look in a list of tools of the
        caller first.

        For a \c tools/call request of a modern protocol version, the tool is looked up before the call is accepted,
        to check the \c Mcp-Param-* headers of the request, and the call uses the tool found then.  An exception
        raised there does not reject the request: the call raises it again where it looks up its tool, and reports
        the error.

        @param cx the request context
        @param name the name of the tool

        @return the tool, or @ref nothing if there is none
    */
    private *hash<McpToolInfo> findToolForCall(hash<auto> cx, string name) {
        return tmap{name};
    }

    #! Returns the tool of a call: the one that the check of the headers of the request found, else the one that
    #! findToolForCall() finds; raises the exception of the lookup of the check of the headers again (qore#10176)
    private:internal *hash<McpToolInfo> findToolForRequest(hash<auto> cx, string name) {
        if (_mcp_call_tool && _mcp_call_tool.name == name) {
            hash<auto> found = remove _mcp_call_tool;
            if (found.ex) {
                throw found.ex.err, found.ex.desc, found.ex.arg;
            }
            return found.info;
        }
        return findToolForCall(cx, name);
    }

    private *list<string> getKnownToolNames(hash<auto> cx) {
        return keys tmap;
    }

    private *hash<auto> makeToolCall(*hash<McpToolInfo> info, *hash<auto> params,
            *hash<McpToolCallContext> call_info) {
        auto rv;
        try {
            rv = info.needs_map ? info.tool(params.arguments."data") : info.tool(params.arguments);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == InputRequiredException) {
                rethrow;
            }
            # put any response body data in the exception description, which formatToolError() gets, as the client
            # gets for the body: a structured body masked and bounded, the text of a body by its size only, as an
            # upstream body can hold credentials (qore#9390)
            if (ex.arg.typeCode() == NT_HASH) {
                # a description that is not a string (an upstream JSON error can give any type) as the client gets
                # it: masked and bounded
                auto desc = ex.desc.typeCode() == NT_STRING ? ex.desc : getClientResponseExcerpt(ex.desc);
                # a hash without a type: reading a key that the hashdecl of an argument (such as
                # RestClient::RestResponseInfo) does not declare raises an exception
                hash<auto> arg = {} + ex.arg;
                if (exists arg."response-body") {
                    ex.desc = sprintf("%s (%s)", desc, getClientBody(arg."response-body"));
                } else if (exists arg.response_body_raw) {
                    # the deserialized body beside the raw octets (as RestClientIo gives it), if it is structured
                    auto body = (arg.body.typeCode() == NT_HASH || arg.body.typeCode() == NT_LIST)
                        ? arg.body
                        : arg.response_body_raw;
                    ex.desc = sprintf("%s (%s)", desc, getClientBody(body));
                }
            }
            # the client gets the error as formatToolError() gives it, in every mode (qore#9312)
            throwClientError(ex, sprintf("executing tool %y with arguments %s", http_mask_value(info.name),
                http_get_value_summary(params.arguments)));
        }
        # If the tool returns a list, treat as pre-formatted MCP content parts
        if (rv.typeCode() == NT_LIST) {
            return checkUiToolFallback(info, {"content": rv});
        }
        # If the tool returns a hash with a "content" key, pass through as-is
        if (rv.typeCode() == NT_HASH && rv.hasKey("content")) {
            return checkUiToolFallback(info, rv);
        }
        return {
            "content": ({
                "type": "text",
                "text": rv.typeCode() == NT_STRING ? rv : make_json(rv),
            },),
        };
    }

    #! Returns the text of upstream response data for an error that is given to the client (qore#9390)
    /** The value is masked and cut down with @ref HttpServer::http_get_masked_excerpt() "http_get_masked_excerpt()",
        and its text is cut to @ref MaxClientResponseExcerptSize characters, followed by a marker giving the number of
        characters omitted; see @ref mcpserverhandler_upstream_errors
    */
    private:internal static string getClientResponseExcerpt(auto value) {
        return McpServerHandler::cutClientText(sprintf("%y", http_get_masked_excerpt(value)),
            MaxClientResponseExcerptSize);
    }

    #! Returns the text of an upstream message body for the client (qore#9390)
    /** A structured body (a hash or a list, as a deserialized body is) is masked and bounded as with
        @ref getClientResponseExcerpt(); the text of any other body, which can hold a credential that no masking
        finds, is not given: only its type and size, as with
        @ref HttpServer::http_get_value_summary() "http_get_value_summary()"
    */
    private:internal static string getClientBody(auto body) {
        if (body.typeCode() == NT_HASH || body.typeCode() == NT_LIST) {
            return McpServerHandler::getClientResponseExcerpt(body);
        }
        return http_get_value_summary(body);
    }

    #! Returns a text cut to the given number of characters, followed by a marker giving the number omitted
    private:internal static string cutClientText(string str, int max) {
        int len = str.length();
        if (len > max) {
            str = str.substr(0, max) + sprintf("... <%d characters omitted>", len - max);
        }
        return str;
    }

    #! Returns an exception text (an error code or a description) for the client: masked, then bounded (qore#9390)
    /** The text is masked with @ref HttpServer::http_mask_data() "http_mask_data()" and then cut to
        @ref MaxClientErrorTextSize characters; keyword masking can change a text that only mentions a credential word
    */
    private:internal static string getClientErrorText(string text) {
        return McpServerHandler::cutClientText(http_mask_data(text), MaxClientErrorTextSize);
    }

    #! Returns the error code and the description of an exception that the client may get (qore#9390)
    /** The description of a \c REST-RESPONSE-ERROR exception with a hash argument, which can be the whole body of
        the response, is replaced by a summary of the response that gives none of its body
        (see @ref getRestResponseSummary()); any other error code and description are masked and bounded
        (see @ref getClientErrorText()).  An integer error code is given as it is; any other error code, such as the
        hash or the list that an upstream JSON error can give, is given as a masked and bounded text (see
        @ref getClientResponseExcerpt()).  See @ref mcpserverhandler_upstream_errors

        @return a hash with the \c err and \c desc keys

        @see getSafeClientError(), which never throws
    */
    private:internal static hash<auto> getMaskedClientError(hash<auto> ex) {
%ifdef QoreDebug
        # test hook (debug build of the library only): makes the masking fail, to test the fallback (qore#9390); it is
        # given no part of the exception, which is not masked yet
        if (McpServerHandler::mask_hook) {
            McpServerHandler::mask_hook();
        }
%endif
        # a hash without a type: the error code and the description can have any type (qore#9390)
        hash<auto> rv = {};
        if (ex.err.typeCode() == NT_STRING) {
            rv.err = McpServerHandler::getClientErrorText(ex.err);
        } else if (ex.err.typeCode() == NT_INT || !exists ex.err) {
            rv.err = ex.err;
        } else {
            rv.err = McpServerHandler::getClientResponseExcerpt(ex.err);
        }
        rv.desc = NOTHING;
        *string summary = McpServerHandler::getRestResponseSummary(ex);
        if (summary) {
            rv.desc = summary;
        } else if (ex.desc.typeCode() == NT_STRING) {
            rv.desc = McpServerHandler::getClientErrorText(ex.desc);
        } else if (exists ex.desc) {
            rv.desc = McpServerHandler::getClientResponseExcerpt(ex.desc);
        }
        return rv;
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that getMaskedClientError() calls before it masks an exception; a debug build of the library
    #! only
    /** For tests (qore#9390): an exception that the hook raises makes the masking fail, so that the error that the
        client gets is the fallback error (see @ref getFallbackClientError()).  The hook is process-wide (it is called
        for every error that the handlers of the process mask) and is given no part of the exception, so only trusted
        code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetMaskHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the masking hook of McpServerHandler", hook);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the masking hook of McpServerHandler from a context with "
                "restricted process control";
        }
        mask_hook = hook;
    }
    #! @endcond
%endif

    #! Returns a summary of an HTTP error response for a \c REST-RESPONSE-ERROR exception, without its body
    /** The REST client gives the body of an error response that it cannot deserialize, or a description with the
        body, as the description of a \c REST-RESPONSE-ERROR exception; its text can hold a credential that no
        masking finds (such as \c "Session \<id\> expired"), so the client gets the status code, the status message
        (masked), the content type and the size of the description instead (qore#9390)

        @return the summary, or nothing if the exception is not a \c REST-RESPONSE-ERROR with a hash argument
    */
    private:internal static *string getRestResponseSummary(hash<auto> ex) {
        if (ex.err != "REST-RESPONSE-ERROR" || ex.arg.typeCode() != NT_HASH) {
            return;
        }
        # the description of an error that throwClientError() already summarized is that summary: another summary of it
        # would give the size of the first one, not the size of the body of the response (qore#9390)
        if (ex.desc.typeCode() == NT_STRING && McpServerHandler::isOwnSummary(ex.desc)) {
            return McpServerHandler::getClientErrorText(ex.desc);
        }
        hash<auto> arg = {} + ex.arg;
        *hash<auto> rhdr = arg."response-headers".typeCode() == NT_HASH ? arg."response-headers" : NOTHING;
        auto code = arg.status_code ?? arg."status-code" ?? arg."response-code" ?? rhdr.status_code;
        auto msg = arg.status_message ?? arg."status-message" ?? rhdr.status_message;
        *hash<auto> hdr = arg.headers.typeCode() == NT_HASH ? arg.headers : (rhdr ?? arg);
        *string ct;
        foreach hash<auto> i in (hdr.pairIterator()) {
            if (i.key.lwr() == "content-type" && i.value.typeCode() == NT_STRING) {
                ct = i.value;
                break;
            }
        }
        string str = "HTTP";
        if (code.intp() && code.toInt() > 0) {
            str += sprintf(" %d", code.toInt());
        }
        if (msg.typeCode() == NT_STRING && msg.val()) {
            str += " " + McpServerHandler::cutClientText(http_mask_data(msg), 100);
        }
        str += " response received; its body is not given";
        list<string> info = ();
        if (ct) {
            push info, McpServerHandler::cutClientText(http_mask_data(ct), 100);
        }
        push info, http_get_value_summary(ex.desc);
        return str + " (" + info.join(", ") + ")";
    }

    #! Returns an exception argument for the client (qore#9390)
    /** An integer argument (a JSON-RPC error code) is given as it is; in a hash or a list argument, at any level,
        the text of a message body (a value of a key in @ref ClientBodyKeys that is not a hash or a list) is replaced
        by its type and size (see @ref replaceClientBodies()); then the argument is masked and cut down with
        @ref HttpServer::http_get_masked_excerpt() "http_get_masked_excerpt()": a hash or a list whose text has at
        most @ref MaxClientResponseExcerptSize characters is given as a hash or list, any other value as a text cut
        to that size (see @ref getClientResponseExcerpt())
    */
    private:internal static auto getClientArg(auto arg) {
        if (!exists arg || arg.typeCode() == NT_INT) {
            return arg;
        }
        int count = 0;
        arg = McpServerHandler::replaceClientBodies(arg, 0, \count);
        auto v = http_get_masked_excerpt(arg);
        if ((v.typeCode() == NT_HASH || v.typeCode() == NT_LIST)
                && sprintf("%y", v).length() <= MaxClientResponseExcerptSize) {
            return v;
        }
        return McpServerHandler::getClientResponseExcerpt(arg);
    }

    #! Returns a value with the text of every message body in it replaced by its type and size (qore#9390)
    /** The text of a message body (a value of a key in @ref ClientBodyKeys, in any case, that is not a hash or a
        list) is given by its size only (see @ref getClientBody()), in hashes and lists at any level down to
        @ref MaxClientArgDepth; a hash or a list below that level is given by its shape only, and the elements after
        the first @ref MaxClientArgElements are not given
    */
    private:internal static auto replaceClientBodies(auto v, int depth, reference<int> count) {
        if (v.typeCode() != NT_HASH && v.typeCode() != NT_LIST) {
            return v;
        }
        if (depth >= MaxClientArgDepth) {
            return http_get_value_summary(v);
        }
        if (v.typeCode() == NT_LIST) {
            list<auto> rv = ();
            foreach auto e in (v) {
                if (++count > MaxClientArgElements) {
                    break;
                }
                push rv, McpServerHandler::replaceClientBodies(e, depth + 1, \count);
            }
            return rv;
        }
        # a hash without a type: the value can be a hash of a hashdecl
        hash<auto> rv = {};
        foreach hash<auto> i in (({} + v).pairIterator()) {
            if (++count > MaxClientArgElements) {
                break;
            }
            rv{i.key} = (ClientBodyKeys{i.key.lwr()} && i.value.typeCode() != NT_HASH
                    && i.value.typeCode() != NT_LIST)
                ? http_get_value_summary(i.value)
                : McpServerHandler::replaceClientBodies(i.value, depth + 1, \count);
        }
        return rv;
    }

    #! Returns the error code and the description of an exception that the client may get; never throws (qore#9390)
    /** As @ref getMaskedClientError(); if the error cannot be made safe, the error code (masked) if it is a string, or
        @ref ClientErrorFallbackCode, and @ref ClientErrorFallbackDesc
    */
    private:internal static hash<auto> getSafeClientError(hash<auto> ex) {
        try {
            return McpServerHandler::getMaskedClientError(ex);
        } catch () {
            return McpServerHandler::getFallbackClientError(ex);
        }
    }

    #! Returns the fixed error that the client gets when the error of an exception cannot be made safe (qore#9390)
    private:internal static hash<auto> getFallbackClientError(hash<auto> ex) {
        hash<auto> rv = {};
        rv.err = ClientErrorFallbackCode;
        if (ex.err.typeCode() == NT_STRING) {
            try {
                rv.err = McpServerHandler::getClientErrorText(ex.err);
            } catch () {
            }
        }
        rv.desc = ClientErrorFallbackDesc;
        return rv;
    }

    #! Logs the exception of a request that the client gets as a new exception, masked as the server log may be read
    #! too (qore#9390)
    private:internal logClientError(string method, auto name, hash<auto> ex) {
        try {
            error("%s %y failed: %s", method, http_mask_value(name), http_get_masked_exception_string(ex));
        } catch () {
            error("%s failed; its exception cannot be logged", method);
        }
    }

    #! Throws an exception for the client: a new exception, without the chained exceptions and the location of the
    #! original, with its error code, description and argument made safe for the client (qore#9390)
    /** If they cannot be made safe, the exception has the error of @ref getFallbackClientError() and no argument
    */
    private:internal static throwForClient(hash<auto> ex) {
        hash<auto> ce;
        auto arg;
        try {
            ce = McpServerHandler::getMaskedClientError(ex);
            arg = McpServerHandler::getClientArg(ex.arg);
        } catch () {
            ce = McpServerHandler::getFallbackClientError(ex);
            remove arg;
        }
        throw ce.err, ce.desc, arg;
    }

    #! Enforces the MCP Apps graceful-degradation rule on a tool result
    /** The extension requires a user interface tool to return a meaningful \c content array
        even when a user interface is available, so that a host which cannot render one — or a
        model reading the transcript rather than the rendered view — still gets the answer.

        A tool that returns only the data its interface renders looks correct against a host
        that renders it and silently returns nothing useful to every other client, which is
        exactly the failure this check exists to make visible.  It is reported as an error from
        the tool rather than a warning, because the alternative is a caller receiving an empty
        successful response.

        @param info the tool that was called
        @param result the result the tool produced

        @return \a result unchanged

        @throw MCP-TOOL-ERROR the tool declares MCP Apps metadata but returned no text content
    */
    private hash<auto> checkUiToolFallback(hash<McpToolInfo> info, hash<auto> result) {
        if (!info.ui) {
            return result;
        }
        foreach auto part in (result.content ?? ()) {
            if (part.typeCode() == NT_HASH && part.type == "text" && part.text.val()) {
                return result;
            }
        }
        throw "MCP-TOOL-ERROR", sprintf("tool %y renders its results in MCP Apps user interface "
            "%y but returned no text content; the MCP Apps extension requires a user interface "
            "tool to return a meaningful content array so that hosts which cannot render the "
            "interface still get the answer", info.name, info.ui.resourceUri);
    }

    private hash<McpToolInfo> getTool(string name, string desc, *AbstractDataProviderType input,
            code<auto(auto)> tool,
            *bool input_initialized, *hash<auto> extra, *AbstractDataProvider prov) {
        if (name.length() > MaxMcpToolNameLength) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("Tool name %y is too long (max %y)", name,
                MaxMcpToolNameLength);
        }
        *hash<auto> input_desc;
        bool needs_map = False;
        if (input) {
            # a type with fields that the input type refers to more than once, including recursively, is described
            # once in the schema's "$defs" and referred to with "$ref", so that the schema grows with the type graph
            _mcp_tddefs = <McpSchemaDefinitionState>{"identities": new DataTypeIdentities()};
            on_exit remove _mcp_tddefs;
            McpServerHandler::countTypeReferences(input, \_mcp_tddefs.counts);
            input_desc = getTypeDescriptionIntern("input", input, prov);
            debug("Creating tool %y (%y) input: %y (%s: %y) -> %y", name, desc, input ? input.getName() : "n/a",
                input ? input.className() : "n/a", keys (input ? input.getFields() : NOTHING), input_desc);
            input_desc = McpServerHandler::addDefinitions(getToolInputDescription(
                McpServerHandler::getRootDescription(input_desc), input.isMandatory(), \needs_map));
        }
        return makeTool(name, desc, input_desc, needs_map, tool, input_initialized, extra);
    }

    #! Returns the tool for the given input type description
    private hash<McpToolInfo> getToolFromTypeInfo(string name, string desc, *hash<DataTypeInfo> input,
            code<auto(auto)> tool, *bool input_initialized, *hash<auto> extra, *AbstractDataProvider prov) {
        if (name.length() > MaxMcpToolNameLength) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("Tool name %y is too long (max %y)", name,
                MaxMcpToolNameLength);
        }
        *hash<auto> input_desc;
        bool needs_map = False;
        if (input) {
            # a type with fields that the description refers to more than once, including recursively, is
            # described once in the schema's "$defs" and referred to with "$ref"
            _mcp_tddefs = <McpSchemaDefinitionState>{"graph": input.type_graph};
            on_exit remove _mcp_tddefs;
            McpServerHandler::countTypeInfoReferences(input, \_mcp_tddefs.counts);
            hash<string, hash<auto!>> memo;
            input_desc = getTypeInfoDescriptionIntern("input", input, prov, \memo);
            input_desc = McpServerHandler::addDefinitions(getToolInputDescription(
                McpServerHandler::getRootDescription(input_desc), input.mandatory, \needs_map));
        }
        return makeTool(name, desc, input_desc, needs_map, tool, input_initialized, extra);
    }

    #! Returns the tool's input schema for the given description of its input type
    /** @param input_desc the JSON schema of the input type, if any
        @param mandatory whether the input is mandatory
        @param needs_map set to @ref True if the input is not an object and is wrapped in a \c "data" property

        @return the tool's input schema, if any
    */
    private *hash<auto> getToolInputDescription(*hash<auto> input_desc, bool mandatory, reference<bool> needs_map) {
        # A wildcard input has no structure to publish.  An optional one keeps the no-input description it
        # has always had, so its tool still receives the arguments hash; a mandatory one could not be
        # published at all before, and is wrapped like any other non-object input
        if (exists input_desc && !input_desc && !mandatory) {
            return;
        }
        if (exists input_desc && input_desc.type != "object") {
            needs_map = True;
            input_desc = {
                "type": "object",
                "properties": {
                    "data": input_desc,
                },
            };
            if (mandatory) {
                input_desc.required = ("data",);
            }
        }
        return input_desc;
    }

    #! Returns the tool info
    private hash<McpToolInfo> makeTool(string name, string desc, *hash<auto> input_desc, bool needs_map,
            code<auto(auto)> tool, *bool input_initialized, *hash<auto> extra) {
        return <McpToolInfo>{
            "name": name,
            "description": getToolDescription(name, input_initialized, extra, desc),
            "input": input_desc ?? getNoInputDescription(name, input_initialized, extra),
            "input_initialized": input_initialized,
            "needs_map": needs_map,
            "tool": tool,
            "extra": extra,
        };
    }

    private string getToolDescription(string name, *bool input_initialized, *hash<auto> extra, string desc) {
        return desc;
    }

    private hash<auto> getNoInputDescription(string name, *bool input_initialized, *hash<auto> extra) {
        return NoInputDescription;
    }

    private hash<auto> getObjectDescription(hash<string, AbstractDataField> fields, *AbstractDataProvider prov,
            *hash<string, bool> tmap) {
        hash<auto> rv += {
            "type": "object",
        };
        list<string> required;
        foreach AbstractDataField field in (fields.iterator()) {
            AbstractDataProviderType t = field.getType();
            # the whole description, as the model reads it to call the tool, and a short one leaves out the syntax of
            # values
            *hash<auto> info = getTypeDescription(field.getName(), field.getDescription(), t, prov, tmap);
            # NOTHING omits the field; an empty description is a field of any value
            if (!exists info) {
                continue;
            }
            string name = field.getName();
            if (field.isMandatory()) {
                required += name;
            }
            *hash<auto> attr = field.getAttributes();
            info = addAllowedValues(name, info, field.getAllowedValues(), attr.ref_data, prov,
                field.getAllowedValuesCreatable());
            info = addElementAllowedValues(name, info, field.getElementAllowedValues(),
                field.getElementAllowedValuesCreatable(), attr.element_ref_data, prov);
            if (exists (auto v = field.getDefaultValue())) {
                info."default" = v;
            }
            rv.properties{name} = info;
        }
        if (required) {
            rv.required = required;
        }
        return rv;
    }

    #! Returns a field's allowed values: its fixed values, or else the reference data the provider reads for it
    /** Tool schemas do not call this method: they list only fixed values (see @ref addAllowedValues()).  A
        subclass can use it to look up the values of a reference-data parameter on demand, for example in a tool
        that searches them.

        @param field the field
        @param prov the data provider that reads the field's reference data, if any

        @return the field's allowed values, if any

        @note reading reference data calls the connected system and can return every record of a kind
    */
    private *list<hash<AllowedValueInfo>> getAllowedValues(AbstractDataField field,
            *AbstractDataProvider prov) {
        if ((*list<hash<AllowedValueInfo>> rv = field.getAllowedValues()) || !prov) {
            return rv;
        }
        *hash<auto> attr = field.getAttributes();
        if (attr.ref_data.val()) {
            return prov.getReferenceDataSafe(attr.ref_data);
        }
    }

    #! Returns the allowed values of a list field's elements: their fixed values, or else their reference data
    /** Like @ref getAllowedValues(), tool schemas do not call this method; a subclass can use it to look up the
        values of a list parameter's elements on demand, for example in a tool that searches them.

        @param field the list field
        @param prov the data provider that reads the reference data of the field's elements, if any

        @return the allowed values of the field's elements, if any

        @note reading reference data calls the connected system and can return every record of a kind

        @since McpServerHandler 1.0
    */
    private *list<hash<AllowedValueInfo>> getElementAllowedValues(AbstractDataField field,
            *AbstractDataProvider prov) {
        if ((*list<hash<AllowedValueInfo>> rv = field.getElementAllowedValues()) || !prov) {
            return rv;
        }
        *hash<auto> attr = field.getAttributes();
        if (attr.element_ref_data.val()) {
            return prov.getElementReferenceDataSafe(attr.element_ref_data, NOTHING);
        }
    }

    #! Adds a parameter's allowed values to its JSON schema
    /** Fixed allowed values are part of the parameter's definition and are listed as the schema's \c "enum", up
        to @ref MaxInlineEnumValues values; a parameter with more is described by their number.  Fixed values that
        only suggest a value (\a creatable) are not an \c "enum", which would reject the other values that the
        parameter accepts; the description lists them, see @ref getSuggestedValuesDescription().

        Reference data is read from the connected system: customers, orders, repositories and other records whose
        number has no bound and which change at any time.  They are never listed and never read to build a schema;
        the parameter's description says where its value comes from instead, see
        @ref getReferenceDataDescription().

        @param name the name of the parameter
        @param info the JSON schema of the parameter
        @param fixed the parameter's fixed allowed values, if any
        @param ref_data the name of the reference data that gives the parameter's values, if any
        @param prov the data provider of the tool, if any
        @param creatable @ref True if the parameter also accepts values that are not in \a fixed

        @return the JSON schema with the allowed values or their description
    */
    private hash<auto> addAllowedValues(string name, hash<auto> info, *list<auto> fixed, *string ref_data,
            *AbstractDataProvider prov, *bool creatable) {
        if (fixed) {
            if (creatable) {
                return McpServerHandler::addDescription(info, getSuggestedValuesDescription(name,
                    (map $1.value, fixed), False));
            }
            if (fixed.size() <= MaxInlineEnumValues) {
                info."enum" = map $1.value, fixed;
                return info;
            }
            return McpServerHandler::addDescription(info, sprintf("The value is one of %d fixed values; a value "
                "that is not one of them is rejected when the tool is called.", fixed.size()));
        }
        if (ref_data.val()) {
            return McpServerHandler::addDescription(info, getReferenceDataDescription(name, ref_data, prov));
        }
        return info;
    }

    #! Returns the description of a parameter whose values are reference data of the connected system
    /** The values are not listed in the tool's schema, so the description tells the caller where a value comes
        from.  A subclass that offers a way to look the values up names it here.

        @param name the name of the parameter
        @param ref_data the name of the reference data that gives the parameter's values
        @param prov the data provider of the tool, if any

        @return the sentence added to the parameter's description
    */
    private string getReferenceDataDescription(string name, string ref_data, *AbstractDataProvider prov) {
        return sprintf("The value identifies an existing record of the connected system (reference data %y); "
            "the values are not listed here: use a value given by the user or returned by another tool.",
            ref_data);
    }

    #! Adds the allowed values of a list parameter's elements to its JSON schema
    /** The elements of a list are described by the schema's \c "items":

        - fixed element values that are the only values accepted are listed as the \c "enum" of \c "items", up to
          @ref MaxInlineEnumValues values; a list with more is described by their number in the parameter's
          description
        - fixed element values that only suggest values (\a creatable) are not listed as an \c "enum", which would
          reject the other values that the parameter accepts; the parameter's description lists them, see
          @ref getSuggestedValuesDescription()
        - reference data of the elements is read from the connected system; like the reference data of a value
          (see @ref addAllowedValues()) it is never listed and never read to build a schema, and the parameter's
          description says where each element comes from instead, see
          @ref getElementReferenceDataDescription()

        @param name the name of the parameter
        @param info the JSON schema of the parameter
        @param fixed the fixed allowed values of the parameter's elements, if any
        @param creatable @ref True if the elements also accept values that are not in \a fixed
        @param ref_data the name of the reference data that gives the values of the parameter's elements, if any
        @param prov the data provider of the tool, if any

        @return the JSON schema with the allowed values of the elements or their description

        @since McpServerHandler 1.0
    */
    private hash<auto> addElementAllowedValues(string name, hash<auto> info, *list<auto> fixed, bool creatable,
            *string ref_data, *AbstractDataProvider prov) {
        if (fixed) {
            if (creatable) {
                return McpServerHandler::addDescription(info, getSuggestedValuesDescription(name,
                    (map $1.value, fixed), True));
            }
            if (fixed.size() <= MaxInlineEnumValues && info.items.typeCode() == NT_HASH) {
                info.items."enum" = map $1.value, fixed;
                return info;
            }
            return McpServerHandler::addDescription(info, sprintf("Each element is one of %d fixed values; a list "
                "with an element that is not one of them is rejected when the tool is called.", fixed.size()));
        }
        if (ref_data.val()) {
            return McpServerHandler::addDescription(info, getElementReferenceDataDescription(name, ref_data, prov));
        }
        return info;
    }

    #! Returns the description of the values that a parameter or the elements of a list parameter suggest
    /** Values that only suggest a value are not the schema's \c "enum", which would reject the other values that
        the parameter accepts, so the description lists them: up to @ref MaxInlineEnumValues values as JSON, and a
        parameter with more by their number.  A subclass can reimplement this method to word the sentence for its
        own presentation.

        @param name the name of the parameter
        @param values the suggested values
        @param for_elements @ref True if the values are suggested for the elements of a list parameter

        @return the sentence added to the parameter's description

        @since McpServerHandler 1.0
    */
    private string getSuggestedValuesDescription(string name, list<auto> values, bool for_elements) {
        if (values.size() > MaxInlineEnumValues) {
            return for_elements
                ? sprintf("Each element can be one of %d suggested values or another value.", values.size())
                : sprintf("The value can be one of %d suggested values or another value.", values.size());
        }
        string text = (map make_json($1), values).join(", ");
        return for_elements
            ? sprintf("Suggested values for each element: %s; other values are accepted too.", text)
            : sprintf("Suggested values: %s; other values are accepted too.", text);
    }

    #! Returns the description of a list parameter whose elements are reference data of the connected system
    /** The values are not listed in the tool's schema, so the description tells the caller where each element comes
        from.  A subclass that offers a way to look the values up names it here, as it does in
        @ref getReferenceDataDescription().

        @param name the name of the parameter
        @param ref_data the name of the reference data that gives the values of the parameter's elements
        @param prov the data provider of the tool, if any

        @return the sentence added to the parameter's description

        @since McpServerHandler 1.0
    */
    private string getElementReferenceDataDescription(string name, string ref_data, *AbstractDataProvider prov) {
        return sprintf("Each element identifies an existing record of the connected system (reference data %y); "
            "the values are not listed here: use values given by the user or returned by another tool.", ref_data);
    }

    #! Appends a sentence to the description of a JSON schema
    /** @param info the JSON schema
        @param text the sentence to append

        @return the JSON schema with the sentence appended to its description
    */
    private static hash<auto> addDescription(hash<auto> info, string text) {
        info.description = info.description.val() ? info.description + " " + text : text;
        return info;
    }

    private *hash<auto> getTypeDescription(string name, *string desc, AbstractDataProviderType t,
            *AbstractDataProvider prov, *hash<string, bool> tmap) {
        *hash<auto> info += getTypeDescriptionIntern(name, t, prov, tmap);
        if (exists info && desc.val()) {
            info.description = desc;
        }
        return info;
    }

    private *hash<auto> getTypeDescriptionIntern(string name, AbstractDataProviderType t,
            *AbstractDataProvider prov, *hash<string, bool> tmap) {
        # "tmap" is passed by value, so it only tracks types on the current path; a type object reachable from more
        # than one parent (i.e. any shared subtype in a type DAG) would therefore have its description rebuilt at
        # every occurrence, which is exponential in the depth of the graph.  Memoize each type's description for
        # the duration of the traversal instead; descriptions are shared by reference, so this bounds both the time
        # and the memory by the number of distinct types in the graph
        bool toplevel = !exists tmap;
        on_exit if (toplevel) {
            remove _mcp_tdmap;
            remove _mcp_tdtrunc;
        }
        string ck = McpServerHandler::getTypeIdentity(t) + "-" + name;
        if (*hash<auto!> cached = _mcp_tdmap{ck}) {
            return cached.value;
        }

        int trunc0 = _mcp_tdtrunc ?? 0;
        *hash<auto> rv = getTypeDescriptionImpl(name, t, prov, tmap);
        # a description truncated by a cycle depends on the path taken to reach the type, so it cannot be memoized
        if ((_mcp_tdtrunc ?? 0) == trunc0) {
            _mcp_tdmap{ck} = {"set": True, "value": rv};
        }
        return rv;
    }

    #! Returns the JSON-schema description of the given type; cycle detection and memoization are done by the caller
    private *hash<auto> getTypeDescriptionImpl(string name, AbstractDataProviderType t,
            *AbstractDataProvider prov, *hash<string, bool> tmap) {
        if (*hash<string, AbstractDataField> fields = t.getFields()) {
            string uh = McpServerHandler::getTypeIdentity(t);
            # a type that the input type refers to more than once, including recursively, is described once in the
            # schema's "$defs" and referred to with "$ref"
            if (_mcp_tddefs.counts{uh} > 1) {
                hash<auto> ref = McpServerHandler::getDefinitionReference(uh, t.getName());
                if (!_mcp_tddefs.started{uh}) {
                    _mcp_tddefs.started{uh} = True;
                    tmap{uh} = True;
                    _mcp_tddefs.defs{_mcp_tddefs.names{uh}} = McpServerHandler::addConstraints(
                        getObjectDescription(fields, prov, tmap), t.getConstraints());
                }
                return ref;
            }
            if (tmap{uh}) {
                # count the truncation so that every type on the cycle's path is excluded from the cache as well
                _mcp_tdtrunc = (_mcp_tdtrunc ?? 0) + 1;
                return {
                    "type": "object",
                };
            }
            tmap{uh} = True;
            return McpServerHandler::addConstraints(getObjectDescription(fields, prov, tmap), t.getConstraints());
        }
        int type = t.getBaseTypeCode();
        if ((type == NT_LIST) && (*AbstractDataProviderType et = t.getElementType())
            && exists (*hash<auto> h = getTypeDescriptionIntern("items", et, prov, tmap))) {
            return McpServerHandler::addConstraints({
                "type": "array",
                "items": getTypeDescription("items", "array items", et, prov, tmap),
            }, t.getConstraints());
        }

        # "auto!" so that a literal description whose values share a type (e.g. the binary type's
        # hash<string, string>) accepts a default value or constraint of another type
        hash<auto!> info;

        switch (type) {
            case NT_DATE:
            case NT_STRING:
                info.type = "string";
                break;

            case NT_INT:
                info.type = "integer";
                break;

            case NT_BOOLEAN:
                info.type = "boolean";
                break;

            case NT_NUMBER:
            case NT_FLOAT:
                info.type = "number";
                break;

            case NT_LIST:
                info = {
                    "type": "array",
                    "items": {
                    },
                };
                break;

            case NT_HASH:
                info.type = "object";
                break;

            case NT_BINARY:
                info = {
                    "type": "string",
                    "format": "base64",
                };
                break;

            # a wildcard (any value, or a union of different base types) is described as the JSON schema that
            # accepts any value; an empty description is still a description, so callers distinguish it from
            # NOTHING (omit the parameter) with "exists"
            case NT_ALL:
                info = {};
                break;

            case NT_OBJECT:
                if (!t.isMandatory()) {
                    return;
                }
                throw "TOOL-ARG-ERROR", sprintf("Tool parameter %y requires a value of type %y", name,
                    t.getBaseTypeName());

            case NT_NOTHING:
            case NT_NULL:
                return;

            default:
                throw "TOOL-ARG-ERROR", sprintf("Tool parameter %y has unsupported type %y (%s)", name,
                    t.getBaseTypeName(), t.className());
        }

        if (exists (auto v = t.getDefaultValue())) {
            info."default" = v;
        }
        return McpServerHandler::addConstraints(info, t.getConstraints());
    }

    #! Adds the JSON schema keywords for the given validation constraints to a JSON schema
    /** @param info the JSON schema
        @param constraints the validation constraints of the type described by \a info, if any

        @return the JSON schema with the keywords for the constraints that apply to its type
    */
    private static hash<auto> addConstraints(hash<auto> info, *hash<auto> constraints) {
        if (!constraints) {
            return info;
        }
        switch (info.type) {
            case "integer":
            case "number":
                map info{$1.value} = constraints{$1.key}, {
                    "minimum": "minimum", "maximum": "maximum", "exclusive_minimum": "exclusiveMinimum",
                    "exclusive_maximum": "exclusiveMaximum", "multiple_of": "multipleOf",
                }.pairIterator(), exists constraints{$1.key};
                break;
            case "string":
                map info{$1.value} = constraints{$1.key}, {
                    "min_length": "minLength", "max_length": "maxLength", "pattern": "pattern",
                }.pairIterator(), exists constraints{$1.key};
                # enumerated values are compared as strings, so they describe string values only
                if (constraints.enum_values && !info."enum") {
                    if (constraints.enum_values.size() <= MaxInlineEnumValues) {
                        info."enum" = constraints.enum_values;
                    } else {
                        info = McpServerHandler::addDescription(info, sprintf("The value is one of %d fixed "
                            "values; a value that is not one of them is rejected when the tool is called.",
                            constraints.enum_values.size()));
                    }
                }
                break;
            case "array":
                map info{$1.value} = constraints{$1.key}, {
                    "min_items": "minItems", "max_items": "maxItems", "unique_items": "uniqueItems",
                }.pairIterator(), exists constraints{$1.key};
                break;
            case "object":
                map info{$1.value} = constraints{$1.key}, {
                    "min_properties": "minProperties", "max_properties": "maxProperties",
                }.pairIterator(), exists constraints{$1.key};
                break;
        }
        return info;
    }

    #! Returns a reference to the definition of a type in the schema's \c "$defs", which it then has
    /** @param key the identity of the type
        @param type_name the name of the type, from which the name of the definition is made

        @return a JSON schema with a \c "$ref" to the definition
    */
    private static hash<auto> getDefinitionReference(string key, string type_name) {
        *string def = _mcp_tddefs.names{key};
        if (!def) {
            # a readable name that is a JSON pointer token as it is, made unique within the schema
            string base = type_name.val() ? type_name : "type";
            base =~ s/[^A-Za-z0-9_.-]+/_/g;
            def = base;
            int i = 2;
            while (_mcp_tddefs.taken{def}) {
                def = sprintf("%s_%d", base, i++);
            }
            _mcp_tddefs.taken{def} = True;
            _mcp_tddefs.names{key} = def;
        }
        return {
            "\$ref": "#/\$defs/" + def,
        };
    }

    #! Returns the identity of a type in the schema being built
    /** The type of a member of a hashdecl is a new object each time that it is read, so a hashdecl that refers to itself
        has no end of type objects (qore#10289)
    */
    private static string getTypeIdentity(AbstractDataProviderType t) {
        return _mcp_tddefs.identities ? _mcp_tddefs.identities.get(t) : get_object_unique_hash(t);
    }

    #! Counts the references to each type with fields that a type refers to, by the type's identity
    /** The types below a type are counted the first time it is reached, so a type referred to from more than one
        place, or recursively, has a count of two or more
    */
    private static countTypeReferences(AbstractDataProviderType t, reference<hash<string, int>> counts) {
        if (t.getFields()) {
            string uh = McpServerHandler::getTypeIdentity(t);
            if (counts{uh}++) {
                return;
            }
        }
        foreach AbstractDataField field in (t.getFields().iterator()) {
            McpServerHandler::countTypeReferences(field.getType(), \counts);
        }
        if (*AbstractDataProviderType et = t.getElementType()) {
            McpServerHandler::countTypeReferences(et, \counts);
        }
        if (t instanceof QoreUnionDataType) {
            map McpServerHandler::countTypeReferences($1, \counts), cast<QoreUnionDataType>(t).getUnionTypes();
        }
    }

    #! Returns the type of the description's type table that a reference refers to
    /** @throw TOOL-ARG-ERROR the reference refers to a type that is not in the description's type table
    */
    private static hash<auto> getReferencedTypeInfo(hash<auto> info) {
        *hash<auto> rv = _mcp_tddefs.graph{info.type_ref};
        if (!rv) {
            throw "TOOL-ARG-ERROR", sprintf("type %y refers to type %y, which is not in the type table of the "
                "description", info.name, info.type_ref);
        }
        return rv;
    }

    #! Counts the references to each type with fields in a type description, by unique key
    /** The descriptions below a type are counted the first time the type is reached, and a recursion marker counts
        as a reference to the enclosing type, so a type referred to from more than one place, or recursively, has a
        count of two or more
    */
    private static countTypeInfoReferences(hash<auto> info, reference<hash<string, int>> counts) {
        # a reference to a type of the description's type table is that type, which has the reference's key
        if (info.type_ref) {
            info = McpServerHandler::getReferencedTypeInfo(info);
        }
        if ((info.fields || (info.recursive && info.base_type == "hash")) && info.unique_key.val()) {
            if (counts{info.unique_key}++) {
                return;
            }
        }
        foreach hash<auto> field in (info.fields.iterator()) {
            if (field.type.typeCode() == NT_HASH) {
                McpServerHandler::countTypeInfoReferences(field.type, \counts);
            }
        }
        if (info.element_type.typeCode() == NT_HASH) {
            McpServerHandler::countTypeInfoReferences(info.element_type, \counts);
        }
        foreach auto union_type in (info.union_types) {
            if (union_type.typeCode() == NT_HASH) {
                McpServerHandler::countTypeInfoReferences(union_type, \counts);
            }
        }
    }

    #! Returns the description of the root of a schema, which is its definition if it is a recursive type
    /** The root of a tool's input schema describes an object, so it is never a reference
    */
    private static *hash<auto> getRootDescription(*hash<auto> rv) {
        if (rv."\$ref".typeCode() == NT_STRING && rv.size() == 1) {
            return _mcp_tddefs.defs{rv."\$ref".substr(8)};
        }
        return rv;
    }

    #! Adds the definitions of the shared and recursive types of a schema at its root
    private static *hash<auto> addDefinitions(*hash<auto> rv) {
        if (exists rv && _mcp_tddefs.defs) {
            rv."\$defs" = _mcp_tddefs.defs;
        }
        return rv;
    }

    #! Returns the JSON schema for a type description; descriptions shared in the description are converted once
    /** @param name the name of the value
        @param info the type description
        @param prov a data provider to resolve reference data for allowed values, if any
        @param memo JSON schemas by unique key and name, for the duration of the conversion

        @return the JSON schema, or @ref nothing if the value is omitted

        @throw TOOL-ARG-ERROR the type cannot be described
    */
    private *hash<auto> getTypeInfoDescriptionIntern(string name, hash<auto> info, *AbstractDataProvider prov,
            reference<hash<string, hash<auto!>>> memo) {
        *string ck = info.unique_key.val() ? info.unique_key + "-" + name : NOTHING;
        if (ck && (*hash<auto!> cached = memo{ck})) {
            return cached.value;
        }
        *hash<auto> rv = getTypeInfoDescriptionImpl(name, info, prov, \memo);
        if (ck) {
            memo{ck} = {"value": rv};
        }
        return rv;
    }

    #! Returns the JSON schema for a type description, like getTypeDescriptionImpl() for a type object
    private *hash<auto> getTypeInfoDescriptionImpl(string name, hash<auto> info, *AbstractDataProvider prov,
            reference<hash<string, hash<auto!>>> memo) {
        # a reference to a type of the description's type table is that type, which has the reference's key
        if (info.type_ref) {
            info = McpServerHandler::getReferencedTypeInfo(info);
        }
        # what the type is made of is not known, so it must not be published as a type without fields
        if (info.shortened) {
            throw "TOOL-ARG-ERROR", sprintf("the description of type %s is shortened: it does not say what the type is "
                "made of; use a complete description, such as the one with a type table that "
                "DataTypeGraphBuilder::getDescription() returns", AbstractDataProvider::getErrorName(info.name));
        }
        # a type that the description refers to more than once, including with a recursion marker, is described
        # once in the schema's "$defs" and referred to with "$ref"
        if ((info.fields || (info.recursive && info.base_type == "hash")) && info.unique_key.val()
                && _mcp_tddefs.counts{info.unique_key} > 1) {
            string key = info.unique_key;
            hash<auto> ref = McpServerHandler::getDefinitionReference(key, info.name);
            if (info.fields && !_mcp_tddefs.started{key}) {
                _mcp_tddefs.started{key} = True;
                _mcp_tddefs.defs{_mcp_tddefs.names{key}} = McpServerHandler::addConstraints(
                    getObjectInfoDescription(info.fields, prov, \memo), info.constraints);
            }
            return ref;
        }
        if (info.fields) {
            return McpServerHandler::addConstraints(getObjectInfoDescription(info.fields, prov, \memo),
                info.constraints);
        }
        # a type truncated by a cycle in its description
        if (info.recursive && info.base_type == "hash") {
            return {
                "type": "object",
            };
        }
        if (info.base_type == "list" && info.element_type
            && exists (*hash<auto> h = getTypeInfoDescription("items", "array items", info.element_type,
                prov, \memo))) {
            return McpServerHandler::addConstraints({
                "type": "array",
                "items": h,
            }, info.constraints);
        }

        hash<auto!> rv;
        switch (info.base_type) {
            case "date":
            case "string":
                rv.type = "string";
                break;
            case "int":
                rv.type = "integer";
                break;
            case "bool":
                rv.type = "boolean";
                break;
            case "number":
            case "float":
                rv.type = "number";
                break;
            case "list":
                rv = {
                    "type": "array",
                    "items": {},
                };
                break;
            case "hash":
                rv.type = "object";
                break;
            case "binary":
                rv = {
                    "type": "string",
                    "format": "base64",
                };
                break;
            case "auto":
            case "all":
                rv = {};
                break;
            case "object":
                if (!info.mandatory) {
                    return;
                }
                throw "TOOL-ARG-ERROR", sprintf("Tool parameter %y requires a value of type %y", name,
                    info.base_type);
            case "nothing":
            case "null":
                return;
            default:
                throw "TOOL-ARG-ERROR", sprintf("Tool parameter %y has unsupported type %y (%s)", name,
                    info.base_type, info.name);
        }
        if (exists info.default_value) {
            rv."default" = info.default_value;
        }
        return McpServerHandler::addConstraints(rv, info.constraints);
    }

    #! Returns the JSON schema for a type description with the given description text
    private *hash<auto> getTypeInfoDescription(string name, *string desc, hash<auto> info,
            *AbstractDataProvider prov, reference<hash<string, hash<auto!>>> memo) {
        *hash<auto> rv = getTypeInfoDescriptionIntern(name, info, prov, \memo);
        if (exists rv && desc.val()) {
            rv += {"description": desc};
        }
        return rv;
    }

    #! Returns the JSON schema for the field descriptions of an object, like getObjectDescription()
    private hash<auto> getObjectInfoDescription(hash<auto> fields, *AbstractDataProvider prov,
            reference<hash<string, hash<auto!>>> memo) {
        hash<auto!> rv = {
            "type": "object",
        };
        list<string> required;
        foreach hash<auto> field in (fields.iterator()) {
            # the whole description; see getObjectDescription()
            *hash<auto> info = getTypeInfoDescription(field.name, field.desc, field.type, prov, \memo);
            # NOTHING omits the field; an empty description is a field of any value
            if (!exists info) {
                continue;
            }
            if (field.type.mandatory) {
                required += field.name;
            }
            info = addAllowedValues(field.name, info, field.allowed_values, field.attr.ref_data, prov,
                field.allowed_values_creatable);
            info = addElementAllowedValues(field.name, info, field.element_allowed_values,
                field.element_allowed_values_creatable ?? False, field.attr.element_ref_data, prov);
            if (exists field.default_value) {
                info."default" = field.default_value;
            }
            rv.properties{field.name} = info;
        }
        if (required) {
            rv.required = required;
        }
        return rv;
    }

    #
    # Task Management Methods
    #

    #! Generates a unique task ID
    /** The ID is \c "task-" followed by 128 random bits from a cryptographically secure random number generator
        (@ref Qore::get_random_bytes() "get_random_bytes()") in hexadecimal: it cannot be guessed or derived from
        another ID, and it holds no information about the host or the process.

        @return a new task ID

        @see @ref mcpserverhandler_task_owner
    */
    private string generateTaskId() {
        return "task-" + get_random_bytes(TaskIdRandomBytes).toHex();
    }

    #! Returns the owner identity of a request for its tasks
    /** The identity is recorded as the @ref McpTaskInfo::owner "owner" of every task that the request creates, and
        it is compared with the owner of a task by @ref isTaskOwner() for every request for an existing task: in
        \c tasks/get, \c tasks/update, \c tasks/cancel, \c tasks/result, \c tasks/list, a \c tools/call with a
        \c clientOperationId that names an existing task, \c notifications/cancelled and the \c tasksStatus
        notifications of \c subscriptions/listen.

        The default implementation returns \c "principal:" followed by the authenticated principal of the request
        (@ref getRequestPrincipal()) if there is one, else \c "session:" followed by the session of the request
        (\c mcp_session) if there is one, else @ref nothing.  An application that identifies its callers in another
        way, for example by tenant, reimplements it to return its own identity.

        This method is called outside the handler's locks; an exception that it raises when a task is accessed is
        logged and the task is treated as not owned by the caller.

        @param cx the request context, as the methods of the handler get it

        @return the owner identity of the request, or @ref nothing if the request has none, in which case the tasks
        that it creates are accessible to every request without an identity that knows their ID

        @see @ref mcpserverhandler_task_owner
    */
    *string getTaskOwner(hash<auto> cx) {
        *string principal = cx.hasKey("mcp_principal")
            ? cx.mcp_principal
            : getRequestPrincipal(cx, cx.hdr.typeCode() == NT_HASH ? cx.hdr : {});
        if (principal.val()) {
            return "principal:" + principal;
        }
        if (cx.mcp_session.typeCode() == NT_STRING && cx.mcp_session.val()) {
            return "session:" + cx.mcp_session;
        }
    }

    #! Returns @ref True if the request may access the given task
    /** Called for every request for an existing task (see @ref getTaskOwner()).  A task that the request may not
        access gets exactly the same answer as a task ID that does not exist, so a caller cannot tell whether
        another caller's task exists.

        The default implementation compares the @ref McpTaskInfo::owner "owner" of the task with
        @ref getTaskOwner() for the request: they must be equal, where @ref nothing equals only @ref nothing (and an
        empty string).  An application reimplements it to apply its own rule, for example to let an administrator
        access every task.

        This method is called outside the handler's locks; an exception that it raises is logged and the task is
        treated as not owned by the caller.

        @param cx the request context, as the methods of the handler get it
        @param task the task

        @return @ref True if the request may access the task

        @see @ref mcpserverhandler_task_owner
    */
    bool isTaskOwner(hash<auto> cx, hash<McpTaskInfo> task) {
        return (task.owner ?? "") == (getTaskOwner(cx) ?? "");
    }

    #! Returns @ref True if the request may access the given task; fails closed
    private:internal bool callerOwnsTask(hash<auto> cx, hash<McpTaskInfo> task) {
        try {
            return isTaskOwner(cx, task);
        } catch (hash<ExceptionInfo> ex) {
            error("task owner check failed for task %y; the task is treated as not owned by the caller: %s",
                task.taskId, http_get_masked_exception_string(ex));
            return False;
        }
    }

    #! Returns the idempotency key of a request scoped to the owner identity of the request
    /** The owner is length-prefixed so that no two pairs of owner and key give the same string.
    */
    private:internal static string getOperationKey(*string owner, string clientOperationId) {
        return owner.val()
            ? sprintf("o%d:%s:%s", owner.size(), owner, clientOperationId)
            : "-:" + clientOperationId;
    }

    #! Creates a new task for background execution
    /** A task-augmented \c tools/call of a session creates its task with this method.  If another request with the
        same idempotency key stored its task after the call looked the key up, the default returns that task, which
        the call gives to its request only if getTaskByClientOperationId() and isTaskOwner(), asked again, give it
        to the request; otherwise the call creates a task of its own with this method (qore#10176).  A
        reimplementation that does not call this method creates a task in every call.

        @param sessionId the session ID
        @param method the method that created this task
        @param params the original request parameters
        @param ttl optional TTL in milliseconds (defaults to defaultTaskTtl)
        @param requestId optional request ID from the original request
        @param clientOperationId optional client idempotency key
        @param owner the owner identity of the task (see @ref getTaskOwner())
        @return the new task info, or the task that the key names (see above)
    */
    private hash<McpTaskInfo> createTask(string sessionId, string method, *hash<auto> params, *int ttl,
            *auto requestId, *string clientOperationId, *string owner) {
        # for a task-augmented tools/call, the task that the key of the request names is returned if a request stored
        # it after the call looked the key up; the lookup and the store are one step (qore#10176)
        hash<auto> rv = createOrGetTask(sessionId, method, params, ttl, requestId, clientOperationId, owner,
            _mcp_create_task.reuse ?? False);
        if (rv.existing) {
            _mcp_create_task.existing = True;
        }
        return rv.task;
    }

    #! Creates a new task, or returns the task that the idempotency key of the request already names
    /** The key is looked up and the new task is stored in one step under the write lock, so that two requests with
        the same key at the same time do not both create a task (qore#10176).

        @param sessionId the session ID
        @param method the method that created this task
        @param params the original request parameters
        @param ttl optional TTL in milliseconds (defaults to defaultTaskTtl)
        @param requestId optional request ID from the original request
        @param clientOperationId optional client idempotency key
        @param owner the owner identity of the task (see @ref getTaskOwner())
        @param reuse if @ref True and the key of \a clientOperationId and \a owner names a task of the session, that
        task is returned and no task is created

        @return \c task: the task; \c existing: @ref True if it is the task that the key named
    */
    private:internal hash<auto> createOrGetTask(string sessionId, string method, *hash<auto> params, *int ttl,
            *auto requestId, *string clientOperationId, *string owner, bool reuse) {
        string taskId = generateTaskId();
        date now = now_us();

        hash<McpTaskInfo> task = <McpTaskInfo>{
            "taskId": taskId,
            "status": McpTaskStatus::Working,
            "createdAt": now,
            "lastUpdatedAt": now,
            "ttl": ttl ?? defaultTaskTtl,
            "pollInterval": defaultPollInterval,
            "method": method,
            "params": params,
            "sessionId": sessionId,
            "requestId": requestId,
            "progressToken": params._meta.progressToken,
            "clientOperationId": clientOperationId,
            "owner": owner,
            "cond": new Qore::Thread::Condition(),
            "lck": new Qore::Thread::Mutex(),
        };

        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            if (reuse && clientOperationId.val()) {
                *string existing_id = smap{sessionId}.taskOperationIds{getOperationKey(owner, clientOperationId)};
                if (existing_id.val() && smap{sessionId}.tasks{existing_id}) {
                    return {"task": smap{sessionId}.tasks{existing_id}, "existing": True};
                }
            }
            if (smap{sessionId}.tasks.size() >= maxTasksPerSession) {
                throw "MCP-TASK-ERROR", sprintf("Maximum tasks per session (%d) exceeded", maxTasksPerSession);
            }
            smap{sessionId}.tasks{taskId} = task;
            if (clientOperationId.val()) {
                smap{sessionId}.taskOperationIds{getOperationKey(owner, clientOperationId)} = taskId;
            }
        }

        return {"task": task, "existing": False};
    }

    #! Updates a task's status
    /** @param sessionId the session ID
        @param taskId the task ID
        @param status the new status
        @param message optional status message
    */
    private updateTaskStatus(string sessionId, string taskId, string status, *string message) {
        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}.tasks{taskId}) {
                throw "MCP-TASK-ERROR", sprintf("Task %y not found in session %s", taskId,
                    McpServerHandler::getSessionLogId(sessionId));
            }
            hash<McpTaskInfo> task = smap{sessionId}.tasks{taskId};
            task.status = status;
            task.statusMessage = message;
            task.lastUpdatedAt = now_us();
            smap{sessionId}.tasks{taskId} = task;
        }
        sendTaskStatusNotification(sessionId, taskId);
    }

    #! Sets the task result (on completion or error)
    /** @param sessionId the session ID
        @param taskId the task ID
        @param result optional result (for successful completion)
        @param error optional error (for failure)
    */
    private setTaskResult(string sessionId, string taskId, *hash<auto> result, *hash<auto> error) {
        defer_thread_cancel(sub () {
            *hash<McpTaskInfo> task = getTaskInfo(sessionId, taskId);
            if (!task) {
                throw "MCP-TASK-ERROR", sprintf("Task %y not found in session %s", taskId,
                    McpServerHandler::getSessionLogId(sessionId));
            }

            {
                task.lck.lock();
                on_exit task.lck.unlock();

                {
                    AutoWriteLock al(rwl);
                    if (!smap{sessionId}.tasks{taskId}) {
                        throw "MCP-TASK-ERROR", sprintf("Task %y not found in session %s", taskId,
                            McpServerHandler::getSessionLogId(sessionId));
                    }
                    task = smap{sessionId}.tasks{taskId};

                    if (task.status == McpTaskStatus::Cancelled
                            || task.cancelled) {
                        task.status = McpTaskStatus::Cancelled;
                        task.cancelled = True;
                    } else if (error) {
                        task.status = McpTaskStatus::Failed;
                        task.error = error;
                    } else {
                        task.status = McpTaskStatus::Completed;
                        task.result = result;
                    }
                    task.lastUpdatedAt = now_us();
                    smap{sessionId}.tasks{taskId} = task;
                }

                # Signal waiters while holding the condition lock so tasks/result
                # cannot miss completion between checking status and waiting.
                task.cond.broadcast();
            }

            sendTaskStatusNotification(sessionId, taskId);
        });
    }

    #! Stores a background task's result, tolerating a session/task removed mid-execution
    /** A session can be torn down (HTTP \c DELETE or idle expiry) while a tool is still
        executing in the background.  When that happens there is no task to update and no
        client waiting for the result, so it is a benign condition: it is logged and
        ignored rather than allowed to escape as an unhandled exception in the background
        thread.  This keeps session teardown a fast, safe \c remove with no dependency on
        in-progress tasks.

        @param sessionId the session ID
        @param taskId the task ID
        @param result optional result (for successful completion)
        @param error_info optional error (for failure)
    */
    private reportTaskResult(string sessionId, string taskId, *hash<auto> result, *hash<auto> error_info) {
        try {
            setTaskResult(sessionId, taskId, result, error_info);
        } catch (hash<ExceptionInfo> ex) {
            bool exists_task = defer_thread_cancel(bool sub () {
                return exists getTaskInfo(sessionId, taskId);
            });
            try {
                if (!exists_task) {
                    info("Task %y (session %s) was removed before its result could be stored "
                        "(session torn down during execution); discarding result", taskId,
                        McpServerHandler::getSessionLogId(sessionId));
                } else {
                    error("Failed to store result for task %y (session %s): %s", taskId,
                        McpServerHandler::getSessionLogId(sessionId), http_get_masked_exception_string(ex));
                }
            } catch () {
                # ignore logging failure in a cancelled thread
            }
        }
    }

    #! Sends a task status notification to the client
    /** @param sessionId the session ID
        @param taskId the task ID
    */
    private sendTaskStatusNotification(string sessionId, string taskId) {
        hash<McpTaskInfo> task;
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}.tasks{taskId}) {
                return;
            }
            task = smap{sessionId}.tasks{taskId};
            conn = smap{sessionId}.ssemap.firstValue();
        }
        if (!conn) {
            return;
        }
        hash<auto> params = getTaskResponse(task);
        conn.sendNotification("notifications/tasks/status", params);
    }

    #! Sends a notification to a session's SSE connection
    /** @param sessionId the session ID
        @param method the notification method (e.g., "notifications/progress")
        @param params optional notification parameters
    */
    sendSessionNotification(string sessionId, string method, *hash<auto> params) {
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (smap{sessionId}) {
                conn = smap{sessionId}.ssemap.firstValue();
            }
        }
        if (!conn) {
            return;
        }
        try {
            conn.sendNotification(method, params);
        } catch (hash<ExceptionInfo> ex) {
            # Best-effort: a closed/broken stream should not break request handling.
        }
    }

    #! Gets a task's current information
    /** @param sessionId the session ID
        @param taskId the task ID
        @return the task info or NOTHING if not found
    */
    private *hash<McpTaskInfo> getTaskInfo(string sessionId, string taskId) {
        AutoReadLock al(rwl);
        return smap{sessionId}.tasks{taskId};
    }

    #! Returns a task of the session if the request may access it
    /** @param cx the request context
        @param sessionId the session ID
        @param taskId the task ID

        @return the task info, or @ref nothing if the task does not exist or the request may not access it (see
        @ref isTaskOwner()); the two cases are not distinguished
    */
    private *hash<McpTaskInfo> getOwnedTaskInfo(hash<auto> cx, string sessionId, string taskId) {
        *hash<McpTaskInfo> task = getTaskInfo(sessionId, taskId);
        return task && callerOwnsTask(cx, task) ? task : NOTHING;
    }

    #! Cleans up expired tasks for a session
    /** @param sessionId the session ID
        @return the number of tasks cleaned up
    */
    private int cleanupExpiredTasks(string sessionId) {
        date now = now_us();
        list<string> expired;

        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                return 0;
            }
            foreach string tid in (keys smap{sessionId}.tasks) {
                hash<McpTaskInfo> task = smap{sessionId}.tasks{tid};
                # Only clean up terminal tasks
                if (task.status == McpTaskStatus::Completed || task.status == McpTaskStatus::Failed
                        || task.status == McpTaskStatus::Cancelled) {
                    if ((now - task.lastUpdatedAt).durationMilliseconds() > task.ttl) {
                        expired += tid;
                    }
                }
            }
        }

        if (!expired) {
            return 0;
        }

        AutoWriteLock al(rwl);
        foreach string tid in (expired) {
            hash<McpTaskInfo> task = smap{sessionId}.tasks{tid};
            remove smap{sessionId}.tasks{tid};
            # the key is removed only if it names this task: a request that could not access this task can have
            # stored a newer task with the key (qore#10176)
            if (task.clientOperationId.val()) {
                string key = getOperationKey(task.owner, task.clientOperationId);
                if (smap{sessionId}.taskOperationIds{key} == tid) {
                    remove smap{sessionId}.taskOperationIds{key};
                }
            }
        }
        return expired.size();
    }

    #
    # Task API Methods
    #

    #! Handle tasks/get request - get task status by ID
    private *hash<auto> tasksGet(hash<auto> cx, *hash<auto> params) {
        if (cx.mcp_modern) {
            return modernTasksGet(cx, params);
        }
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;
        if (!params.taskId.val()) {
            throw "MCP-TASK-ERROR", "Missing required parameter: taskId";
        }

        *hash<McpTaskInfo> task = getOwnedTaskInfo(cx, sessionId, params.taskId);
        if (!task) {
            throw "MCP-TASK-ERROR", sprintf("Task %y not found", params.taskId);
        }

        return getTaskResponse(task);
    }

    #! Handle tasks/update request - provide requested input to a task awaiting it
    /** Part of the \c tasks extension: when a task moves to
        @ref McpTaskStatus::InputRequired "input_required", its \c tasks/get response carries an
        \c inputRequests map; the client fulfills those requests and submits the answers here.

        @param cx the context hash
        @param params must contain \c taskId, and should contain \c inputResponses

        @return an empty acknowledgment
    */
    private *hash<auto> tasksUpdate(hash<auto> cx, *hash<auto> params) {
        checkModernOnlyMethod(cx, "tasks/update");
        return modernTasksUpdate(cx, params);
    }

    #! Handle tasks/result request - block until task completes and return result
    private *hash<auto> tasksResult(hash<auto> cx, *hash<auto> params) {
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;
        if (!params.taskId.val()) {
            throw "MCP-TASK-ERROR", "Missing required parameter: taskId";
        }

        *hash<McpTaskInfo> task = getOwnedTaskInfo(cx, sessionId, params.taskId);
        if (!task) {
            throw "MCP-TASK-ERROR", sprintf("Task %y not found", params.taskId);
        }

        # Calculate deadline based on timeout or TTL
        int timeout_ms = params.timeout ?? task.ttl;
        date deadline = now_us() + milliseconds(timeout_ms);

        while (True) {
            # Re-fetch before every wait.  The background task may complete
            # between the first lookup and the condition wait; using a stale
            # hash copy would then miss the broadcast and wait until timeout.
            task = getTaskInfo(sessionId, params.taskId);
            if (!task) {
                throw "MCP-TASK-ERROR", sprintf("Task %y was removed", params.taskId);
            }
            if (task.status != McpTaskStatus::Working
                    && task.status != McpTaskStatus::InputRequired) {
                break;
            }

            # Check for cancellation
            if (task.cancelled) {
                throw "MCP-TASK-CANCELLED", sprintf("Task %y was cancelled", params.taskId);
            }

            # Calculate remaining time until deadline
            int remaining_ms = (deadline - now_us()).durationMilliseconds();
            if (remaining_ms <= 0) {
                throw "MCP-TASK-TIMEOUT", sprintf("Task %y did not complete within timeout", params.taskId);
            }

            {
                task.lck.lock();
                on_exit task.lck.unlock();

                # Re-check while holding the condition lock.  setTaskResult()
                # updates status and broadcasts under the same lock, avoiding
                # the lost-wakeup race where completion lands between the
                # status check and wait().
                task = getTaskInfo(sessionId, params.taskId);
                if (!task) {
                    throw "MCP-TASK-ERROR", sprintf("Task %y was removed", params.taskId);
                }
                if (task.status != McpTaskStatus::Working
                        && task.status != McpTaskStatus::InputRequired) {
                    continue;
                }
                if (task.cond.wait(task.lck, remaining_ms)) {
                    task = getTaskInfo(sessionId, params.taskId);
                    if (task && task.status != McpTaskStatus::Working
                            && task.status != McpTaskStatus::InputRequired) {
                        continue;
                    }
                    throw "MCP-TASK-TIMEOUT", sprintf("Task %y did not complete within timeout", params.taskId);
                }
            }

        }

        # Return result or error based on status
        if (task.status == McpTaskStatus::Completed) {
            return task.result;
        } else if (task.status == McpTaskStatus::Failed) {
            throw "MCP-TASK-FAILED", sprintf("Task %y failed: %y", params.taskId, task.error);
        } else if (task.status == McpTaskStatus::Cancelled) {
            throw "MCP-TASK-CANCELLED", sprintf("Task %y was cancelled", params.taskId);
        }
        throw "MCP-TASK-ERROR", sprintf("Task %y has unexpected status: %y", params.taskId, task.status);
    }

    #! Handle tasks/cancel request - cancel a running task
    private *hash<auto> tasksCancel(hash<auto> cx, *hash<auto> params) {
        if (cx.mcp_modern) {
            return modernTasksCancel(cx, params);
        }
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;
        if (!params.taskId.val()) {
            throw "MCP-TASK-ERROR", "Missing required parameter: taskId";
        }

        # the owner is checked outside the lock, as the check can call code of a subclass; the owner of a task
        # does not change
        *hash<McpTaskInfo> task = getOwnedTaskInfo(cx, sessionId, params.taskId);
        {
            AutoWriteLock al(rwl);
            if (!task || !smap{sessionId}.tasks{params.taskId}) {
                throw "MCP-TASK-ERROR", sprintf("Task %y not found", params.taskId);
            }
            task = smap{sessionId}.tasks{params.taskId};

            # Can only cancel running tasks
            if (task.status != McpTaskStatus::Working && task.status != McpTaskStatus::InputRequired) {
                throw "MCP-TASK-ERROR", sprintf("Task %y cannot be cancelled (status: %y)",
                    params.taskId, task.status);
            }

            task.status = McpTaskStatus::Cancelled;
            task.cancelled = True;
            task.statusMessage = params.reason ?? "Cancelled by client";
            task.lastUpdatedAt = now_us();
            smap{sessionId}.tasks{params.taskId} = task;
            if (exists getRequestIdString(task.requestId)) {
                smap{sessionId}.cancellations{task.requestId} = <McpCancellationInfo>{
                    "requestId": task.requestId,
                    "reason": params.reason ?? "Cancelled by client",
                    "receivedAt": now_us(),
                };
                rememberCancellationTombstoneIntern(sessionId,
                    task.requestId);
            }
        }

        # Signal any waiters
        {
            task.lck.lock();
            on_exit task.lck.unlock();
            task.cond.broadcast();
        }

        callCancelHandlers((getTaskCancelKey(sessionId, params.taskId),), params.reason ?? "Cancelled by client");

        sendTaskStatusNotification(sessionId, params.taskId);

        return getTaskResponse(getTaskInfo(sessionId, params.taskId));
    }

    #! Handle tasks/list request - list all tasks for session
    private hash<auto> tasksList(hash<auto> cx, *hash<auto> params) {
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;

        # Clean up expired tasks first
        cleanupExpiredTasks(sessionId);

        list<hash<McpTaskInfo>> session_tasks;
        {
            AutoReadLock al(rwl);
            if (smap{sessionId}) {
                session_tasks = map $1, smap{sessionId}.tasks.iterator();
            }
        }
        list<hash<auto>> tasks = ();
        foreach hash<McpTaskInfo> task in (session_tasks) {
            # Filter by status if requested
            if (params.status.val() && task.status != params.status) {
                continue;
            }
            # only the tasks of the caller are listed; the owner is checked outside the lock, as the check can call
            # code of a subclass
            if (!callerOwnsTask(cx, task)) {
                continue;
            }
            tasks += getTaskResponse(task);
        }

        return {
            "tasks": tasks,
        };
    }

    #! Builds a task response hash
    private hash<auto> getTaskResponse(hash<McpTaskInfo> task) {
        hash<auto> rv = {
            "taskId": task.taskId,
            "status": task.status,
            "createdAt": task.createdAt.format("YYYY-MM-DDTHH:mm:SS.usZ"),
            "lastUpdatedAt": task.lastUpdatedAt.format("YYYY-MM-DDTHH:mm:SS.usZ"),
            "ttl": task.ttl,
            "pollInterval": task.pollInterval,
        };
        if (task.statusMessage.val()) {
            rv.statusMessage = task.statusMessage;
        }
        if (task.clientOperationId.val()) {
            rv.clientOperationId = task.clientOperationId;
        }
        return rv;
    }

    #
    # Resource Subscription Methods
    #

    #! Handle resources/subscribe request
    private *hash<auto> resourcesSubscribe(hash<auto> cx, *hash<auto> params) {
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;
        if (!params.uri.val()) {
            throw "MCP-ARG-ERROR", "Missing required parameter: uri";
        }

        # Verify resource exists
        if (!rmap{params.uri} && !matchResourceTemplate(params.uri)) {
            throw "MCP-RESOURCE-ERROR", sprintf("Resource %y not found", params.uri);
        }

        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            smap{sessionId}.subscriptions{params.uri} = <McpResourceSubscription>{
                "uri": params.uri,
                "sessionId": sessionId,
                "subscribedAt": now_us(),
            };
        }

        return {};
    }

    #! Handle resources/unsubscribe request
    private *hash<auto> resourcesUnsubscribe(hash<auto> cx, *hash<auto> params) {
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID in request";
        }
        string sessionId = cx.mcp_session;
        if (!params.uri.val()) {
            throw "MCP-ARG-ERROR", "Missing required parameter: uri";
        }

        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            remove smap{sessionId}.subscriptions{params.uri};
        }

        return {};
    }

    #! Notifies all subscribers of a resource update
    /** Delivered to legacy sessions that subscribed with \c resources/subscribe and to modern
        \c subscriptions/listen streams that included the URI in \c resourceSubscriptions.

        Safe to call with the handler's write lock held; see @ref notifyToolsListChanged().

        @param uri the URI of the updated resource
    */
    notifyResourceUpdated(string uri) {
        # Collect connections under read lock
        list<McpServerConnection> conns;
        {
            McpHandlerReadLockHelper al(rwl);
            foreach string sid in (keys smap) {
                if (smap{sid}.subscriptions{uri}) {
                    if (*McpServerConnection conn = smap{sid}.ssemap.firstValue()) {
                        conns += conn;
                    }
                }
            }
        }
        foreach McpServerConnection conn in (conns) {
            conn.sendNotification("notifications/resources/updated", {"uri": uri});
        }
        notifySubscribers("resourceSubscriptions", {"uri": uri}, uri);
    }

    #! Notifies clients that the tool list has changed
    /** Sent to legacy sessions with an open event stream and to modern
        \c subscriptions/listen streams that opted in to \c toolsListChanged.

        Safe to call with the handler's write lock held, so a subclass can mutate its
        catalog and announce the change in the same critical section; see
        @ref McpHandlerReadLockHelper.  The notifications themselves are always sent
        outside the lock.
    */
    notifyToolsListChanged() {
        broadcastLegacyNotification(sub (McpServerConnection conn) { conn.sendToolsChangedNotification(); });
        notifySubscribers("toolsListChanged");
    }

    #! Notifies clients that the resource list has changed
    /** Safe to call with the handler's write lock held.

        @see @ref notifyToolsListChanged() */
    notifyResourcesListChanged() {
        broadcastLegacyNotification(sub (McpServerConnection conn) { conn.sendResourcesChangedNotification(); });
        notifySubscribers("resourcesListChanged");
    }

    #! Notifies clients that the prompt list has changed
    /** Safe to call with the handler's write lock held.

        @see @ref notifyToolsListChanged() */
    notifyPromptsListChanged() {
        broadcastLegacyNotification(sub (McpServerConnection conn) { conn.sendPromptsChangedNotification(); });
        notifySubscribers("promptsListChanged");
    }

    #! Calls the given connection method on every legacy session event stream
    private broadcastLegacyNotification(code<nothing(McpServerConnection)> send) {
        list<McpServerConnection> conns;
        {
            McpHandlerReadLockHelper al(rwl);
            foreach string sid in (keys smap) {
                if (*McpServerConnection conn = smap{sid}.ssemap.firstValue()) {
                    conns += conn;
                }
            }
        }
        foreach McpServerConnection conn in (conns) {
            try {
                send(conn);
            } catch (hash<ExceptionInfo> ex) {
                # best effort: a closed stream must not break the caller
            }
        }
    }

    #! Matches a URI against resource templates
    private *hash<McpResourceTemplateInfo> matchResourceTemplate(string uri) {
        foreach hash<auto> i in (rtregex.pairIterator()) {
            if (i.value.match(uri)) {
                return rtmap{i.key};
            }
        }
        return NOTHING;
    }

    #! Returns the anchored pattern of a URI template (RFC 6570, simple expressions)
    /** Each expression (\c "{name}") matches one or more characters other than \c "/"; the other characters of the
        template match themselves (qore#6603: they were regular expression syntax, so a template with \c "(" failed
        every request and \c "." matched any character)
    */
    static string getUriTemplatePattern(string template) {
        string pattern = "^";
        int offset = 0;
        int start;
        while ((start = index(template, "{", offset)) >= 0) {
            int end = index(template, "}", start + 1);
            if (end < 0) {
                # no expression: the rest of the template is literal text
                break;
            }
            if (end == start + 1) {
                # "{}" is not an expression: it is literal text
                pattern += regex_escape(template.substr(offset, end + 1 - offset));
                offset = end + 1;
                continue;
            }
            pattern += regex_escape(template.substr(offset, start - offset)) + "[^/]+";
            offset = end + 1;
        }
        return pattern + regex_escape(template.substr(offset)) + "$";
    }

    #
    # Resource Template Methods
    #

    #! Registers a resource template
    /** @param uriTemplate the URI template (RFC 6570)
        @param name the name of the template
        @param desc the description of the template
        @param mimeType the MIME type of resources generated by this template
        @param reader optional code to read the resource content
        @param annotations optional annotations
    */
    registerResourceTemplate(string uriTemplate, string name, *string desc, *string mimeType,
            *code<auto(hash<auto>, string)> reader,
            *hash<auto> annotations) {
        # the pattern is compiled here, so that a template that cannot be matched is an error of the registration,
        # not of each request (qore#6603)
        Regex re(McpServerHandler::getUriTemplatePattern(uriTemplate));
        rtregex{uriTemplate} = re;
        rtmap{uriTemplate} = <McpResourceTemplateInfo>{
            "uriTemplate": uriTemplate,
            "name": name,
            "description": desc,
            "mimeType": mimeType,
            "reader": reader,
            "annotations": annotations,
        };
    }

    #! Unregisters a resource template
    /** @param uriTemplate the URI template to unregister
        @return True if the template was unregistered, False if it was not found
    */
    bool unregisterResourceTemplate(string uriTemplate) {
        remove rtregex{uriTemplate};
        return exists remove rtmap{uriTemplate};
    }

    #! Handle resources/templates/list request
    private hash<auto> resourcesTemplatesList(hash<auto> cx, *hash<auto> params) {
        return {
            "resourceTemplates": getResourceTemplateList(cx),
        };
    }

    private *list<hash<auto>> getResourceTemplateList(hash<auto> cx) {
        return map (
            "uriTemplate": $1.uriTemplate,
            "name": $1.name,
            "description": $1.description,
            "mimeType": $1.mimeType,
        ) + ($1.annotations ? {"annotations": $1.annotations} : {}), rtmap.iterator();
    }

    #
    # Progress Methods
    #

    #! Sends a progress notification to the client
    /** @param sessionId the session ID
        @param progressToken the progress token
        @param progress the current progress value
        @param total optional total progress value
        @param message optional progress message
    */
    sendProgress(string sessionId, string progressToken, int progress, *int total, *string message) {
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                return;
            }
            conn = smap{sessionId}.ssemap.firstValue();
        }
        if (!conn) {
            return;
        }
        hash<auto> params = {
            "progressToken": progressToken,
            "progress": progress,
        };
        if (exists total) {
            params.total = total;
        }
        if (message.val()) {
            params.message = message;
        }
        conn.sendNotification("notifications/progress", params);
    }

    #! Extracts the progress token from request params
    private *string getProgressToken(*hash<auto> params) {
        return params._meta.progressToken;
    }

    #! Extracts standard MCP task augmentation parameters from a request
    private *hash<auto> getTaskAugmentation(*hash<auto> params) {
        if (!params) {
            return NOTHING;
        }
        if (params.hasKey("task")) {
            if (!params.task) {
                return {};
            }
            if (params.task.typeCode() != NT_HASH) {
                throw "MCP-TASK-ERROR", "tools/call task parameter must be an object";
            }
            return params.task;
        }
        # Backwards compatibility for older Qore clients.  The current MCP
        # Tasks spec uses params.task; _meta.task is accepted only so older
        # clients do not break while they migrate.
        if (params._meta.task) {
            return {};
        }
        return NOTHING;
    }

    #! Extracts optional task TTL from the standard task augmentation hash
    private *int getTaskTtl(*hash<auto> task_params) {
        if (!task_params || !task_params.ttl.val()) {
            return NOTHING;
        }
        int ttl = int(task_params.ttl);
        if (ttl <= 0) {
            throw "MCP-TASK-ERROR", "task.ttl must be a positive integer";
        }
        return ttl;
    }

    #! Extracts a caller idempotency key from request metadata
    private *string getClientOperationId(*hash<auto> params) {
        *string id = params._meta.clientOperationId;
        return id.val() ? id : NOTHING;
    }

    #! Returns an existing task for a caller idempotency key, if it is still retained
    /** @param sessionId the session ID
        @param clientOperationId the caller's idempotency key scoped to the owner identity of the caller (see
        @ref getTaskOwner()); it is not the key as the client sent it

        @return the task, or @ref nothing if there is none; the caller also checks that the request may access the
        task (see @ref isTaskOwner())
    */
    private *hash<McpTaskInfo> getTaskByClientOperationId(string sessionId, string clientOperationId) {
        AutoReadLock al(rwl);
        *string taskId = smap{sessionId}.taskOperationIds{clientOperationId};
        return taskId.val() ? smap{sessionId}.tasks{taskId} : NOTHING;
    }

    #! Returns the task of the request for its idempotency key in the session, if the request may access it
    private:internal *hash<McpTaskInfo> getOwnedTaskByClientOperationId(hash<auto> cx, string sessionId,
            string clientOperationId) {
        *hash<McpTaskInfo> task = getTaskByClientOperationId(sessionId,
            getOperationKey(getTaskOwner(cx), clientOperationId));
        return task && callerOwnsTask(cx, task) ? task : NOTHING;
    }

    #
    # Cancellation Methods
    #

    #! Handles cancellation notification
    private cancelRequest(hash<auto> cx, hash<auto> params) {
        if (!cx.mcp_session.val()) {
            return;
        }
        string sessionId = cx.mcp_session;

        # Validate requestId - must be present
        if (!exists params.requestId) {
            return;
        }

        # Collect cancelled task IDs and their condition/mutex for signaling after lock release
        list<hash<McpTaskInfo>> cancelledTasks;
        list<string> cancelledTaskIds;
        # the requests whose cancel handlers are called
        list<string> cancel_keys;

        # the tasks of the request that the caller may cancel; the owner is checked outside the lock, as the check
        # can call code of a subclass, and the owner of a task does not change
        hash<string, bool> owned_tids;
        {
            list<hash<McpTaskInfo>> candidates;
            {
                AutoReadLock al(rwl);
                if (smap{sessionId}) {
                    candidates = select smap{sessionId}.tasks.values(), $1.requestId == params.requestId;
                }
            }
            foreach hash<McpTaskInfo> task in (candidates) {
                if (callerOwnsTask(cx, task)) {
                    owned_tids{task.taskId} = True;
                }
            }
        }

        # Record the cancellation
        {
            AutoWriteLock al(rwl);
            *string rid = getRequestIdString(params.requestId);
            if (smap{sessionId} && exists rid) {
                # only a request in progress is cancelled: a cancel of an unknown or finished request is ignored, so
                # it is not kept, and a later request that reuses the ID does not start cancelled
                bool active = smap{sessionId}.activeRequests{rid} ?? False;

                # Find and cancel ONLY tasks associated with this specific requestId that the caller owns
                foreach string tid in (keys owned_tids) {
                    *hash<McpTaskInfo> task = smap{sessionId}.tasks{tid};
                    if (!task) {
                        continue;
                    }
                    # Only cancel if task's requestId matches AND task is still running
                    if (task.requestId == params.requestId
                            && (task.status == McpTaskStatus::Working
                                || task.status == McpTaskStatus::InputRequired)) {
                        # Mark task as cancelled
                        task.cancelled = True;
                        task.status = McpTaskStatus::Cancelled;
                        task.statusMessage = params.reason ?? "Request cancelled";
                        task.lastUpdatedAt = now_us();
                        smap{sessionId}.tasks{tid} = task;

                        # Collect for signaling after lock release
                        cancelledTasks += task;
                        cancelledTaskIds += tid;
                        cancel_keys += getTaskCancelKey(sessionId, tid);
                    }
                }

                if (active || cancelledTaskIds) {
                    smap{sessionId}.cancellations{rid} = <McpCancellationInfo>{
                        "requestId": params.requestId,
                        "reason": params.reason,
                        "receivedAt": now_us(),
                    };
                    rememberCancellationTombstoneIntern(sessionId, rid);
                }
                if (active) {
                    cancel_keys += getRequestCancelKey(sessionId, rid);
                }
                # the server-to-client requests waiting for the client (pendingRequests) are keyed by the server's own
                # request IDs, which are unrelated to the client's: they are not looked up with the client's ID
            }
        }

        # Signal waiters and send notifications outside the write lock
        foreach hash<McpTaskInfo> task in (cancelledTasks) {
            {
                task.lck.lock();
                on_exit task.lck.unlock();
                task.cond.broadcast();
            }
        }

        # call the cancel handlers of the requests outside the lock
        callCancelHandlers(cancel_keys, params.reason ?? "Request cancelled");

        # Send status notifications for cancelled tasks
        foreach string tid in (cancelledTaskIds) {
            sendTaskStatusNotification(sessionId, tid);
        }
    }

    #! Checks if a request has been cancelled
    /** @param sessionId the session ID
        @param requestId the request ID
        @return True if the request has been cancelled
    */
    bool isRequestCancelled(string sessionId, auto requestId) {
        AutoReadLock al(rwl);
        return smap{sessionId}.cancellations{requestId}.val()
            || cancelledRequestTombstones{sessionId}{requestId.toString()};
    }

    private rememberCancellationTombstoneIntern(string sessionId,
            auto requestId) {
        # a JSON-RPC ID can be 0 or "0", which are False
        if (!exists getRequestIdString(requestId)) {
            return;
        }
        cancelledRequestTombstones{sessionId}{requestId.toString()} = True;
    }

    private clearCancellationTombstone(string sessionId, auto requestId) {
        if (!exists getRequestIdString(requestId)) {
            return;
        }
        AutoWriteLock al(rwl);
        if (!cancelledRequestTombstones{sessionId}) {
            return;
        }
        remove cancelledRequestTombstones{sessionId}{requestId.toString()};
        if (!cancelledRequestTombstones{sessionId}) {
            remove cancelledRequestTombstones{sessionId};
        }
    }

    #! Marks a cancellation as processed
    /** @param sessionId the session ID
        @param requestId the request ID
    */
    markCancellationProcessed(string sessionId, auto requestId) {
        AutoWriteLock al(rwl);
        if (smap{sessionId}.cancellations{requestId}) {
            smap{sessionId}.cancellations{requestId}.processed = True;
        }
    }

    #! Cancels all in-progress tasks and pending requests for a session
    /** Invoked automatically on explicit session teardown — an HTTP \c DELETE of the
        session and idle session expiry — so cooperative tools stop promptly and any
        \c tasks/result waiters are released instead of blocking until timeout.  It is
        deliberately \b not invoked on routine SSE notification-stream disconnects:
        clients reconnect their listener while background tasks keep running, so a
        listener drop must not cancel work (see @ref reportTaskResult(), which keeps
        result storage safe if the session is removed mid-execution).  May also be
        called directly for explicit, application-driven teardown.

        Acquires the @ref ServerSentEventHandler::ServerSentEventHandler::rwl "rwl" write lock internally, so it must be called \b before
        (not nested inside) any caller-held write lock.

        @param sessionId the session ID
        @param reason the cancellation reason
    */
    cancelSessionRequests(string sessionId, string reason = "session disconnected") {
        list<hash<McpTaskInfo>> cancelledTasks;
        list<string> cancelledTaskIds;
        int syncCount;
        # the requests whose cancel handlers are called
        list<string> cancel_keys;

        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}) {
                return;
            }

            # Cancel all working tasks
            foreach string tid in (keys smap{sessionId}.tasks) {
                hash<McpTaskInfo> task = smap{sessionId}.tasks{tid};
                if (task.status == McpTaskStatus::Working
                        || task.status == McpTaskStatus::InputRequired) {
                    task.cancelled = True;
                    task.status = McpTaskStatus::Cancelled;
                    task.statusMessage = reason;
                    task.lastUpdatedAt = now_us();
                    smap{sessionId}.tasks{tid} = task;
                    cancelledTasks += task;
                    cancelledTaskIds += tid;
                    cancel_keys += getTaskCancelKey(sessionId, tid);

                    # Also record as a cancellation for isRequestCancelled() checks
                    if (exists getRequestIdString(task.requestId)) {
                        smap{sessionId}.cancellations{task.requestId} = <McpCancellationInfo>{
                            "requestId": task.requestId,
                            "reason": reason,
                            "receivedAt": now_us(),
                        };
                        rememberCancellationTombstoneIntern(sessionId,
                            task.requestId);
                    }
                }
            }

            # Cancel active synchronous requests (non-task tools/call in progress)
            foreach string rid in (keys smap{sessionId}.activeRequests) {
                smap{sessionId}.cancellations{rid} = <McpCancellationInfo>{
                    "requestId": rid,
                    "reason": reason,
                    "receivedAt": now_us(),
                };
                rememberCancellationTombstoneIntern(sessionId, rid);
                cancel_keys += getRequestCancelKey(sessionId, rid);
            }
            syncCount = smap{sessionId}.activeRequests.size();

            # Complete all pending server-to-client requests
            foreach string rid in (keys smap{sessionId}.pendingRequests) {
                if (!smap{sessionId}.pendingRequests{rid}.completed) {
                    smap{sessionId}.pendingRequests{rid}.error = {
                        "code": -32800,
                        "message": reason,
                    };
                    smap{sessionId}.pendingRequests{rid}.completed = True;
                }
            }
        }

        # Signal waiters outside the write lock
        foreach hash<McpTaskInfo> task in (cancelledTasks) {
            {
                task.lck.lock();
                on_exit task.lck.unlock();
                task.cond.broadcast();
            }
        }

        callCancelHandlers(cancel_keys, reason);

        if (cancelledTaskIds || syncCount) {
            info("Session %s: cancelled %d task(s) and %d synchronous request(s): %s",
                McpServerHandler::getSessionLogId(sessionId), cancelledTaskIds.size(), syncCount, reason);
        }
    }

    #! Returns the form of a session ID in the log: a fingerprint, as the ID is a bearer value (qore#9192)
    /** The server finds a session by its ID alone, so a logged ID would let anyone who reads the log use the session;
        the fingerprint, the first 12 hexadecimal digits of the SHA-256 hash of the ID, tells the log lines of a
        session apart without giving the ID

        @param sid the session ID

        @return \c "<session fingerprint XXXXXXXXXXXX>", or \c "<no session>" without an ID
    */
    static string getSessionLogId(*string sid) {
        if (!sid.val()) {
            return "<no session>";
        }
        return sprintf("<session fingerprint %s>", SHA256(sid).substr(0, 12));
    }

    #! Checks if the current tool call has been cancelled
    /** Can be called from within a tool implementation to check if the client has disconnected
        or sent a cancellation notification.

        @return True if the current call has been cancelled

        @note this method uses the thread-local \c McpToolCallContext to find the session and request IDs
    */
    static bool isCallCancelled() {
        *hash<McpToolCallContext> ctx = McpCallContextHelper::get();
        if (!ctx) {
            return False;
        }
        # the JSON-RPC request ID (cx.id is the ID of the HTTP connection)
        if (!ctx.handler || !ctx.sid || !exists ctx.cx.jsonid) {
            ctx.handler.info("isCallCancelled: missing context: handler=%y sid=%s cx.jsonid=%y",
                exists ctx.handler, McpServerHandler::getSessionLogId(ctx.sid), ctx.cx.jsonid);
            return False;
        }
        bool rv = ctx.handler.isRequestCancelled(ctx.sid, ctx.cx.jsonid);
        if (rv) {
            ctx.handler.info("isCallCancelled: request %y in session %s IS cancelled", ctx.cx.jsonid,
                McpServerHandler::getSessionLogId(ctx.sid));
        }
        return rv;
    }

    #! Registers code to call when the current request is cancelled
    /** Can be called from within a tool implementation (or a resource reader or prompt handler) to be told
        at once when its request is cancelled, instead of polling @ref isCallCancelled(): for example to close a
        blocking call that the cancel should end.

        The handler is called exactly once, with one argument, the reason for the cancel (a string), when the
        request is cancelled while it is in progress, by any of:
        - a \c notifications/cancelled notification for the request
        - a \c tasks/cancel request for the task that runs the call (session tasks and
          \c modern tasks)
        - the cancel of all requests of the call's session (@ref cancelSessionRequests(): an HTTP \c DELETE of the
          session, the expiry of the session, or a direct call)

        It is called in the thread that cancels the request, after the server's locks were released, so it may
        call the server's API; it should only signal the call to stop (cancel a token, close a connection) and
        return: it must not wait for the call to end, since the end of the request waits for handlers that are
        running (see below).  An exception it raises is caught and logged; the other handlers are called anyway.

        A handler registered after the request was cancelled is called at once, in the calling thread, before
        this method returns.

        A handler that was not called is removed when its request ends, and no handler of a request runs after
        its request ended: the end of a request waits for its own handlers that a cancel is calling at that time
        (never for another request's), and a handler of a request that ends before the cancel calls it is not
        called.  A handler can also be removed before with @ref removeCallCancelHandler().

        Only a request in progress can be cancelled: a \c notifications/cancelled for a request that is not in
        progress is ignored, and the cancel of a request is forgotten when the request ends, so a later request
        with the same ID does not start cancelled.

        @param handler the code to call when the request is cancelled; it is called with one argument, the reason
        for the cancel, and its return value is ignored

        @return the ID of the handler, for @ref removeCallCancelHandler(); NOTHING when there is no current call,
        or the current call cannot be cancelled (a request with no session on a \c modern protocol
        version, other than a task)

        @par Example:
        @code{.py}
%requires McpServerHandler
%requires QoreLlmUtils

hash<auto> sub myTool(*hash<auto> args) {
    QoreLlmUtils::LlmCancellation token();
    *int id = McpServerHandler::addCallCancelHandler(sub (string reason) { token.cancel(reason); });
    on_exit if (id) {
        McpServerHandler::removeCallCancelHandler(id);
    }
    return callModel(args, token);
}
        @endcode

        @note isCallCancelled() keeps working; a handler and polling can be used together

        @since %McpServerHandler 1.1
    */
    static *int addCallCancelHandler(code handler) {
        *hash<McpToolCallContext> ctx = McpCallContextHelper::get();
        *hash<McpCallCancelScopeInfo> scope = McpCallContextHelper::getCancelScope();
        if (!ctx.handler || !scope) {
            return;
        }
        return ctx.handler.addCallCancelHandlerIntern(scope, handler);
    }

    #! Removes a handler registered with @ref addCallCancelHandler() that was not called
    /** Must be called in the call that registered the handler: a handler of another request is not removed.

        @param id the ID @ref addCallCancelHandler() returned

        @return True when the handler was removed; False when it was called already, its request ended, it was
        registered for another request than the current one, the ID is unknown, or there is no current call

        @since %McpServerHandler 1.1
    */
    static bool removeCallCancelHandler(int id) {
        *hash<McpToolCallContext> ctx = McpCallContextHelper::get();
        *hash<McpCallCancelScopeInfo> scope = McpCallContextHelper::getCancelScope();
        if (!ctx.handler || !scope) {
            return False;
        }
        # only a handler of the current request
        return ctx.handler.cancel_registry.removeHandler(id, scope.key);
    }

    #! Returns the number of requests in progress that can be cancelled and of cancel handlers not yet called
    /** @return a hash with the keys \c requests (the requests in progress that can be cancelled) and
        \c handlers (the handlers registered with @ref addCallCancelHandler() that were neither called nor
        removed)

        @since %McpServerHandler 1.1
    */
    hash<string, int> getCallCancelInfo() {
        return cancel_registry.getInfo();
    }

    #! Called by @ref addCallCancelHandler() between reading the request's cancel state and registering the handler
    /** Does nothing; a test reimplements it to cancel the request at that point.

        @param scope_key the key of the request

        @since %McpServerHandler 1.1
    */
    private nothing callCancelHandlerRegistering(string scope_key) {
    }

    #! Registers a cancel handler for a request in progress; see @ref addCallCancelHandler()
    private:internal *int addCallCancelHandlerIntern(hash<McpCallCancelScopeInfo> scope, code handler) {
        *string reason = getCallCancelScopeReason(scope);
        callCancelHandlerRegistering(scope.key);
        *hash<auto> rv = cancel_registry.add(scope.key, handler, exists reason);
        if (!rv) {
            return;
        }
        if (rv.run) {
            on_exit cancel_registry.dispatched(scope.key);
            callCancelHandler(scope.key, handler, reason ?? "Request cancelled");
        }
        return rv.id;
    }

    #! Returns the reason for the cancel of a request, or NOTHING when it was not cancelled
    private:internal *string getCallCancelScopeReason(hash<McpCallCancelScopeInfo> scope) {
        AutoReadLock al(rwl);
        switch (scope.kind) {
            case "m": {
                *hash<McpTaskInfo> task = mtasks{scope.taskId};
                if (task.status == McpTaskStatus::Cancelled) {
                    return task.statusMessage ?? "Cancelled by client";
                }
                return;
            }
            case "t": {
                *hash<McpTaskInfo> task = smap{scope.sid}.tasks{scope.taskId};
                if (task.cancelled) {
                    return task.statusMessage ?? "Request cancelled";
                }
                break;
            }
        }
        if (!exists scope.requestId) {
            return;
        }
        if (*hash<McpCancellationInfo> c = smap{scope.sid}.cancellations{scope.requestId}) {
            return c.reason ?? "Request cancelled";
        }
        if (cancelledRequestTombstones{scope.sid}{scope.requestId}) {
            return "Request cancelled";
        }
    }

    #! Calls the cancel handlers of the given requests that were not cancelled before
    /** Must be called without the server's locks held.
    */
    private:internal callCancelHandlers(*list<string> key_list, string reason) {
        if (!key_list) {
            return;
        }
        # each request's handlers are taken just before they are called, so the end of a request never waits for the
        # handlers of the other requests cancelled with it
        foreach string key in (cancel_registry.take(key_list)) {
            list<code> handlers = cancel_registry.beginDispatch(key);
            if (!handlers) {
                continue;
            }
            on_exit cancel_registry.dispatched(key);
            foreach code handler in (handlers) {
                callCancelHandler(key, handler, reason);
            }
        }
    }

    #! Calls one cancel handler, logging any exception it raises
    private:internal callCancelHandler(string key, code handler, string reason) {
        try {
            handler(reason);
        } catch (hash<ExceptionInfo> ex) {
            error("cancel handler of request %y raised an exception: %s", key,
                http_get_masked_exception_string(ex));
        }
    }

    #! Called when the end of a request must wait for its cancel handlers that a cancel is calling
    /** Does nothing; a test reimplements it to see that the request waits.  Called with an internal lock held: it
        must only signal.

        @param scope_key the key of the request

        @since %McpServerHandler 1.1
    */
    private nothing callCancelScopeEndWaiting(string scope_key) {
    }

    #! Makes a call context current in this thread, with the cancel scope of its request if it can be cancelled
    private:internal McpCallContextHelper enterCallContext(hash<McpToolCallContext> call_info,
            *hash<McpCallCancelScopeInfo> scope) {
        return new McpCallContextHelper(call_info, cancel_registry, scope, sub (string key) {
            callCancelScopeEndWaiting(key);
        });
    }

    #! Returns a JSON-RPC request ID as a string, or NOTHING when there is none
    /** An ID can be 0 or \c "0", which are False, so an ID is tested with this, not its truth value.
    */
    private:internal static *string getRequestIdString(auto requestId) {
        switch (requestId.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_STRING: {
                string rid = requestId.toString();
                return rid.size() ? rid : NOTHING;
            }
        }
    }

    #! Tracks a request in a session as in progress for cancellation, if it has a session and an ID
    /** @param cx the request context containing the session and JSON-RPC ID

        @return the request ID to give endActiveRequest(), or NOTHING when the request is not tracked
    */
    private:internal *string beginActiveRequest(hash<auto> cx) {
        *string rid = getRequestIdString(cx.jsonid);
        if (!cx.mcp_session.val() || !exists rid) {
            return;
        }
        AutoWriteLock al(rwl);
        if (!smap{cx.mcp_session}) {
            return;
        }
        smap{cx.mcp_session}.activeRequests{rid} = True;
        return rid;
    }

    #! Ends the tracking of a request in a session; its cancel state ends with it
    private:internal endActiveRequest(hash<auto> cx, *string rid) {
        if (!exists rid) {
            return;
        }
        defer_thread_cancel(sub () {
            AutoWriteLock al(rwl);
            if (smap{cx.mcp_session}) {
                remove smap{cx.mcp_session}.activeRequests{rid};
            }
        });
        clearRequestCancellation(cx.mcp_session, rid);
    }

    #! Removes the cancel state of a request ID in a session: its cancellation and its tombstone
    private:internal clearRequestCancellation(string sessionId, auto requestId) {
        *string rid = getRequestIdString(requestId);
        if (!exists rid) {
            return;
        }
        defer_thread_cancel(sub () {
            AutoWriteLock al(rwl);
            if (smap{sessionId}) {
                remove smap{sessionId}.cancellations{rid};
            }
            if (cancelledRequestTombstones{sessionId}) {
                remove cancelledRequestTombstones{sessionId}{rid};
                if (!cancelledRequestTombstones{sessionId}) {
                    remove cancelledRequestTombstones{sessionId};
                }
            }
        });
    }

    #! Returns the cancel registry key of a request in a session
    private:internal static string getRequestCancelKey(string sessionId, auto requestId) {
        return "r:" + sessionId + ":" + requestId.toString();
    }

    #! Returns the cancel registry key of a task in a session
    private:internal static string getTaskCancelKey(string sessionId, string taskId) {
        return "t:" + sessionId + ":" + taskId;
    }

    #! Returns the cancel scope of a request in a session, or NOTHING when it cannot be cancelled
    private:internal *hash<McpCallCancelScopeInfo> getRequestCancelScope(hash<auto> cx) {
        *string rid = getRequestIdString(cx.jsonid);
        if (!cx.mcp_session.val() || !exists rid) {
            return;
        }
        return <McpCallCancelScopeInfo>{
            "key": getRequestCancelKey(cx.mcp_session, rid),
            "kind": "r",
            "sid": cx.mcp_session,
            "requestId": rid,
        };
    }

    #
    # Server-to-Client Request Methods
    #

    #! Sends a request to the client and waits for a response
    /** @param sessionId the session ID
        @param conn the SSE connection to use
        @param method the method name
        @param params the request parameters
        @param timeout_ms the timeout in milliseconds
        @return the response from the client
        @throw MCP-TIMEOUT if the request times out
        @throw MCP-CLIENT-ERROR if the client returns an error
    */
    private hash<auto> sendClientRequestAndWait(string sessionId, McpServerConnection conn, string method,
            hash<auto> params, int timeout_ms) {
        # The waiter must be registered under the ID the request is actually sent with, and
        # before it goes out: the client's answer is matched by JSON-RPC ID, and it can arrive
        # before this thread gets back to the map.
        int id = getNextIdForSession(sessionId);
        string requestId = id.toString();

        hash<McpPendingRequest> pending = <McpPendingRequest>{
            "requestId": requestId,
            "method": method,
            "sentAt": now_us(),
            "timeout_ms": timeout_ms,
            "cond": new Qore::Thread::Condition(),
            "lck": new Qore::Thread::Mutex(),
        };

        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            smap{sessionId}.pendingRequests{requestId} = pending;
        }

        on_exit defer_thread_cancel(sub () {
            AutoWriteLock al(rwl);
            remove smap{sessionId}.pendingRequests{requestId};
        });

        # Send the request
        conn.sendRequestWithId(id, method, params);

        # Wait for response
        pending.lck.lock();
        on_exit pending.lck.unlock();

        if (pending.cond.wait(pending.lck, timeout_ms)) {
            throw "MCP-TIMEOUT", sprintf("Client request %y timed out after %d ms", method, timeout_ms);
        }

        # Re-fetch from session map to get updated response
        hash<McpPendingRequest> result;
        {
            AutoReadLock al(rwl);
            result = smap{sessionId}.pendingRequests{requestId};
        }

        if (result.error) {
            throw "MCP-CLIENT-ERROR", sprintf("Client returned error: %y", result.error);
        }

        return result.response ?? {};
    }

    #! Handles a client response to a server-initiated request
    /** This should be called when receiving a response with an ID that matches a pending request
        @param cx the context
        @param response the response hash
    */
    handleClientResponse(hash<auto> cx, hash<auto> response) {
        if (!cx.mcp_session.val()) {
            return;
        }
        string sessionId = cx.mcp_session;

        if (!exists response.id) {
            return;
        }
        # responses are matched by JSON-RPC ID; normalize it to the map's key type so that an
        # ID the client echoed back as a string still matches one that was sent as a number
        string requestId = response.id.toString();

        hash<McpPendingRequest> pending;
        {
            AutoWriteLock al(rwl);
            if (!smap{sessionId}.pendingRequests{requestId}) {
                return;
            }
            pending = smap{sessionId}.pendingRequests{requestId};

            if (response.error) {
                smap{sessionId}.pendingRequests{requestId}.error = response.error;
            } else {
                smap{sessionId}.pendingRequests{requestId}.response = response.result;
            }
            smap{sessionId}.pendingRequests{requestId}.completed = True;
        }

        # Signal waiters
        pending.lck.lock();
        on_exit pending.lck.unlock();
        pending.cond.broadcast();
    }

    #
    # Multi Round-Trip Request (MRTR) Methods
    #

    #! Obtains additional input from the client while handling a request
    /** This is the era-independent way for a tool, prompt, or resource handler to ask the
        client for elicitation input, an LLM completion, or the client's root list.  The
        calling code is identical in both protocol eras; only the wire mechanics differ:

        - With a \c modern client the server cannot send
          requests of its own.  Instead this method raises an internal exception that the
          calling MCP method converts into an \c InputRequiredResult carrying the requests and
          an opaque, integrity-protected \c requestState.  The client gathers the input and
          <i>retries the original request</i> with the responses attached, at which point this
          method returns them.  The call therefore behaves like a coroutine suspension point:
          the handler runs from the beginning again on the retry.
        - With a \c legacy client the requests are sent on the
          session's event stream and this method blocks until the client answers.

        @param input_requests a hash of server-assigned identifier to request object; each
            value must be a hash with \c method and \c params members, where \c method is one
            of \c "elicitation/create", \c "sampling/createMessage", or \c "roots/list"
        @param state optional server state to carry across the round trip; recovered from
            @ref McpToolCallContext::requestState "the call context" when the handler runs
            again, and integrity-protected so that a client cannot tamper with it
        @param timeout_ms optional timeout for the legacy blocking round trip

        @return a hash of the same identifiers to the client's responses

        @throw MCP-CAPABILITY-ERROR the client did not declare support for one of the
            requested interaction types
        @throw MCP-SERVER-ARG-ERROR \a input_requests is empty or malformed
        @throw MCP-CONTEXT-ERROR called outside the handling of an MCP request

        @par Example:
        @code
        handler.registerTool("deploy", "Deploy a build", input, sub (hash<auto> args) {
            hash<auto> answers = McpServerHandler::getToolCallContext().handler.requestInput({
                "confirm": {
                    "method": "elicitation/create",
                    "params": {
                        "mode": "form",
                        "message": sprintf("Really deploy %y to production?", args.build),
                        "requestedSchema": ConfirmSchema,
                    },
                },
            });
            if (answers.confirm.action != "accept") {
                return {"content": ({"type": "text", "text": "cancelled"},)};
            }
            return deploy(args.build);
        });
        @endcode
    */
    hash<auto> requestInput(hash<auto> input_requests, auto state, *int timeout_ms) {
        if (!input_requests) {
            throw "MCP-SERVER-ARG-ERROR", "requestInput() requires at least one input request";
        }
        *hash<McpToolCallContext> call_ctx = McpCallContextHelper::get();
        if (!call_ctx) {
            throw "MCP-CONTEXT-ERROR", "requestInput() may only be called while handling an "
                "MCP request";
        }

        hash<auto> client_caps = call_ctx.cx.mcp_modern
            ? (call_ctx.cx.mcp_client_capabilities ?? {})
            : (getSessionClientCapabilities(call_ctx.sid) ?? {});
        checkInputRequestCapabilities(input_requests, client_caps);

        if (!call_ctx.cx.mcp_modern) {
            return requestInputLegacy(call_ctx, input_requests, timeout_ms);
        }

        # if the client already answered these requests on a retry, hand the answers back
        *hash<auto> responses = call_ctx.inputResponses;
        if (responses) {
            bool complete = True;
            foreach string key in (keys input_requests) {
                if (!responses.hasKey(key)) {
                    complete = False;
                    break;
                }
            }
            if (complete) {
                # return only the responses to the requests asked for here: a retry may carry
                # answers to requests raised at other suspension points too
                return responses{keys input_requests};
            }
        }

        # suspend the request: the caller converts this into an InputRequiredResult
        throw InputRequiredException, "additional client input is required to complete this "
            "request", {
                "inputRequests": input_requests,
                "state": state,
            };
    }

    #! Verifies that the client declared support for every requested interaction type
    /** A server must not send an input request for a capability the client did not declare in
        the request's \c _meta.
    */
    private checkInputRequestCapabilities(hash<auto> input_requests, hash<auto> client_caps) {
        list<string> missing = ();
        foreach hash<auto> i in (input_requests.pairIterator()) {
            *string method = i.value.method;
            if (!method.val()) {
                throw "MCP-SERVER-ARG-ERROR", sprintf("input request %y has no \"method\" member",
                    i.key);
            }
            *string cap = InputRequestCapabilities{method};
            if (!cap.val()) {
                throw "MCP-SERVER-ARG-ERROR", sprintf("input request %y uses unsupported method "
                    "%y; supported methods: %y", i.key, method, keys InputRequestCapabilities);
            }
            # a capability is declared by the presence of its key; the value is a settings
            # object that is very often empty, and an empty hash is false in a boolean context
            if (!client_caps.hasKey(cap) && !missing.contains(cap)) {
                missing += cap;
            }
        }
        if (missing) {
            McpCallContextHelper::setErrorData({"requiredCapabilities": missing});
            throw "MCP-CAPABILITY-ERROR", sprintf("this request requires client capabilities "
                "that the client did not declare: %y", missing),
                MCP_Err_MissingRequiredClientCapability;
        }
    }

    #! Performs the legacy blocking server-to-client round trip for @ref requestInput()
    private hash<auto> requestInputLegacy(hash<McpToolCallContext> call_ctx,
            hash<auto> input_requests, *int timeout_ms) {
        *string sessionId = call_ctx.sid;
        if (!sessionId.val()) {
            throw "MCP-SESSION-ERROR", "no MCP session for a server-to-client request";
        }
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            conn = smap{sessionId}.ssemap.firstValue();
        }
        if (!conn) {
            throw "MCP-CONNECTION-ERROR", "No active connection for session";
        }

        hash<auto!> rv = {};
        foreach hash<auto> i in (input_requests.pairIterator()) {
            int default_timeout = i.value.method == "sampling/createMessage"
                ? samplingTimeout
                : elicitationTimeout;
            rv{i.key} = sendClientRequestAndWait(sessionId, conn, i.value.method,
                i.value.params ?? {}, timeout_ms ?? default_timeout);
        }
        return rv;
    }

    #! Returns the capabilities a legacy client declared during \c initialize
    private *hash<auto> getSessionClientCapabilities(*string sessionId) {
        if (!sessionId.val()) {
            return;
        }
        AutoReadLock al(rwl);
        return smap{sessionId}.clientCapabilities;
    }

    #! Builds an \c InputRequiredResult from a suspended request
    /** @param cx the request context
        @param method the method being suspended
        @param params the request parameters
        @param info the \c inputRequests and server \c state from the suspension

        @return the \c InputRequiredResult hash
    */
    private hash<auto> makeInputRequiredResult(hash<auto> cx, string method, *hash<auto> params,
            *hash<auto> info) {
        hash<auto!> rv = {
            "resultType": McpResultType::InputRequired,
            "requestState": request_state.encode(method, params, info.state, cx.mcp_principal),
        };
        if (info.inputRequests) {
            rv.inputRequests = info.inputRequests;
        }
        return rv;
    }

    #! Recovers the MRTR state a client echoed back on a retry
    /** @param cx the request context
        @param method the retried method
        @param params the retried request parameters

        @return a hash with \c inputResponses and \c requestState members to place in the call
            context

        @throw MCP-REQUEST-STATE-ERROR the echoed state failed verification
    */
    private hash<auto> getMrtrRetryContext(hash<auto> cx, string method, *hash<auto> params) {
        hash<auto!> rv = {};
        if (params.inputResponses.typeCode() == NT_HASH) {
            rv.inputResponses = params.inputResponses;
        }
        if (params.requestState.typeCode() == NT_STRING) {
            try {
                rv.requestState = request_state.decode(params.requestState, method, params,
                    cx.mcp_principal);
            } catch (hash<ExceptionInfo> ex) {
                # the client supplied the value, so this is an invalid-parameter error, not an
                # internal one; the description never echoes the offending value back
                rethrow ex.err, ex.desc, JRE_InvalidParams;
            }
        }
        return rv;
    }

    #
    # Sampling Methods
    #

    #! Requests an LLM completion from the client
    /** @param sessionId the session ID
        @param request the sampling request with messages, modelPreferences, etc.
        @param timeout_ms optional timeout (defaults to samplingTimeout)
        @return the sampling response
        @throw MCP-CAPABILITY-ERROR if client does not support sampling
    */
    hash<auto> requestSampling(string sessionId, hash<auto> request, *int timeout_ms) {
        # with a modern client the server cannot initiate a request; route through MRTR instead
        if (McpCallContextHelper::get().cx.mcp_modern) {
            return requestInput({
                "sampling": {
                    "method": "sampling/createMessage",
                    "params": request,
                },
            }, NOTHING, timeout_ms).sampling;
        }

        # Check client capabilities
        *hash<auto> clientCaps;
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            clientCaps = smap{sessionId}.clientCapabilities;
            conn = smap{sessionId}.ssemap.firstValue();
        }

        # a capability is declared by the presence of its key; its value is a settings object
        # that is very often empty, and an empty hash is false in a boolean context
        if (!clientCaps.hasKey("sampling")) {
            throw "MCP-CAPABILITY-ERROR", "Client does not support sampling";
        }
        if (!conn) {
            throw "MCP-CONNECTION-ERROR", "No active connection for session";
        }

        return sendClientRequestAndWait(sessionId, conn, "sampling/createMessage", request,
            timeout_ms ?? samplingTimeout);
    }

    #
    # Elicitation Methods
    #

    #! Requests form input from the client
    /** @param sessionId the session ID
        @param message the message to display to the user
        @param schema the JSON Schema for the form
        @param timeout_ms optional timeout (defaults to elicitationTimeout)
        @return the elicitation response with action and content
        @throw MCP-CAPABILITY-ERROR if client does not support elicitation
    */
    hash<auto> requestElicitationForm(string sessionId, string message, hash<auto> schema, *int timeout_ms) {
        # with a modern client the server cannot initiate a request; route through MRTR instead
        if (McpCallContextHelper::get().cx.mcp_modern) {
            return requestInput({
                "elicitation": {
                    "method": "elicitation/create",
                    "params": {
                        "mode": "form",
                        "message": message,
                        "requestedSchema": schema,
                    },
                },
            }, NOTHING, timeout_ms).elicitation;
        }

        # Check client capabilities
        *hash<auto> clientCaps;
        *McpServerConnection conn;
        {
            AutoReadLock al(rwl);
            if (!smap{sessionId}) {
                throw "MCP-SESSION-ERROR", sprintf("Session %y not found", sessionId);
            }
            clientCaps = smap{sessionId}.clientCapabilities;
            conn = smap{sessionId}.ssemap.firstValue();
        }

        # see the note on capability presence in requestSampling()
        if (!clientCaps.hasKey("elicitation")) {
            throw "MCP-CAPABILITY-ERROR", "Client does not support elicitation";
        }
        if (!conn) {
            throw "MCP-CONNECTION-ERROR", "No active connection for session";
        }

        hash<auto> params = {
            "message": message,
            "requestedSchema": schema,
        };

        return sendClientRequestAndWait(sessionId, conn, "elicitation/create", params,
            timeout_ms ?? elicitationTimeout);
    }

    #
    # Tasks extension (io.modelcontextprotocol/tasks)
    #

    #! Returns @ref True if the client declared support for the MCP tasks extension
    /** A server must never return a task handle to a client that did not declare the
        extension in its per-request capabilities.

        @param cx the request context

        @return @ref True if the client opted in
    */
    bool clientSupportsTasks(hash<auto> cx) {
        return cx.mcp_client_capabilities.extensions.hasKey(MCP_ExtensionTasks);
    }

    #! Verifies that a client may request task execution for the given tool
    /** Called when a modern \c tools/call carries the \c task augmentation, which is the
        client asking for the call to run as a task.  Such a request is refused rather than
        silently downgraded to a synchronous call, because a client that asked for a task
        expects a task handle back and cannot recognize a plain result as an answer.

        @param cx the request context
        @param info the tool being called

        @throw MCP-TASK-ERROR the client did not declare the tasks extension, or the tool
            declares @ref McpClient::MCP_TaskSupportForbidden

        @see @ref shouldCreateTask() for the server-side policy applied when the client sends
            no augmentation
    */
    private checkTaskAugmentationAllowed(hash<auto> cx, hash<McpToolInfo> info) {
        if (!clientSupportsTasks(cx)) {
            throw "MCP-TASK-ERROR", sprintf("tool %y was called with the task augmentation, "
                "but the client did not declare the %y extension in its capabilities",
                info.name, MCP_ExtensionTasks), JRE_InvalidParams;
        }
        if (info.extra.execution.taskSupport == MCP_TaskSupportForbidden) {
            throw "MCP-TASK-ERROR", sprintf("tool %y cannot be executed as a task; it "
                "declares taskSupport %y", info.name, MCP_TaskSupportForbidden),
                JRE_InvalidParams;
        }
    }

    #! Decides whether a modern request with no task augmentation should run as a task
    /** This is the server's own policy, applied only when the client did not ask for task
        execution itself.  The default creates a task when the client declared the extension
        and the tool declares \c execution.taskSupport as @ref McpClient::MCP_TaskSupportRequired;
        reimplement in subclasses to apply a different policy, for example to also use tasks
        for @ref McpClient::MCP_TaskSupportOptional tools, or to decide from the arguments how long the
        call will take.

        A client that sends the \c task augmentation is honored regardless of what this
        method returns, so narrowing the policy in a subclass cannot refuse a task the client
        legitimately requested; declare \c execution.taskSupport as
        @ref McpClient::MCP_TaskSupportForbidden to forbid tasks for a tool.

        @param cx the request context
        @param info the tool being called
        @param params the \c tools/call parameters

        @return @ref True to create a task instead of running the call synchronously
    */
    bool shouldCreateTask(hash<auto> cx, hash<McpToolInfo> info, *hash<auto> params) {
        return clientSupportsTasks(cx)
            && info.extra.execution.taskSupport == MCP_TaskSupportRequired;
    }

    #! Creates a task for a modern request and starts executing it in the background
    private hash<auto> toolsCallAsModernTask(hash<auto> cx, hash<McpToolInfo> info,
            *hash<auto> params) {
        # A modern task ID is a durable handle with no session to expire alongside it, so the
        # store is pruned as it is written to; otherwise terminal tasks would accumulate for
        # the lifetime of the process.
        cleanupExpiredModernTasks();

        *string operation_id = getClientOperationId(params);
        if (operation_id.val()) {
            if (*hash<McpTaskInfo> existing = getOwnedModernTaskByOperationId(cx, operation_id)) {
                return makeCreateTaskResult(existing);
            }
        }

        *string owner = getTaskOwner(cx);
        string taskId = generateTaskId();
        date now = now_us();
        hash<McpTaskInfo> task = <McpTaskInfo>{
            "taskId": taskId,
            "status": McpTaskStatus::Working,
            "createdAt": now,
            "lastUpdatedAt": now,
            "ttl": getTaskTtl(params.task) ?? defaultTaskTtl,
            "pollInterval": modernPollInterval,
            "method": "tools/call",
            "params": params,
            "sessionId": "",
            "modern": True,
            "requestId": cx.jsonid,
            "progressToken": params._meta{MCP_MetaProgressToken},
            "clientOperationId": operation_id,
            "owner": owner,
            "creatorContext": cx,
            "cond": new Qore::Thread::Condition(),
            "lck": new Qore::Thread::Mutex(),
        };
        # a request with the same key that stored its task after the lookup above gives its task to this one, if the
        # lookup, asked again outside the lock, gives it to this request; otherwise the request gets a task of its
        # own, as when the lookup above does not give it the task (qore#10176)
        if (*hash<McpTaskInfo> existing = storeModernTask(task, operation_id, True)) {
            *hash<McpTaskInfo> owned = getOwnedModernTaskByOperationId(cx, operation_id);
            if (owned.taskId == existing.taskId) {
                return makeCreateTaskResult(owned);
            }
            storeModernTask(task, operation_id, False);
        }

        try {
            background self.executeModernTask(taskId, info, cx);
        } catch (hash<ExceptionInfo> ex) {
            try {
                if (operation_id.val()) {
                    string op_key = getOperationKey(owner, operation_id);
                    AutoWriteLock al(rwl);
                    if (mtask_operation_ids{op_key} == taskId) {
                        remove mtask_operation_ids{op_key};
                    }
                }
                logClientError("tasks/get", info.name, ex);
                hash<auto> ce = McpServerHandler::getSafeClientError(ex);
                setModernTaskResult(taskId, McpTaskStatus::Failed, NOTHING, {
                    "code": JRE_InternalError,
                    "message": sprintf("%s: %s", ce.err, ce.desc),
                });
            } catch () {
            }
            rethrow;
        }
        return makeCreateTaskResult(task);
    }

    #! Stores a new modern task, unless the idempotency key of the request already names a task
    /** The key is looked up and the task is stored in one step under the write lock, so that two requests with the
        same key at the same time do not both create a task (qore#10176).

        @param task the new task
        @param operation_id the caller's idempotency key, if any
        @param reuse if @ref True and the key of \a operation_id and the owner of \a task names a task, the task is
        not stored

        @return the task that the key names, if \a reuse is @ref True and there is one, else @ref nothing, and the
        task is stored
    */
    private:internal *hash<McpTaskInfo> storeModernTask(hash<McpTaskInfo> task, *string operation_id, bool reuse) {
        *string owner = task.owner;
        string taskId = task.taskId;
        {
            AutoWriteLock al(rwl);
            if (reuse && operation_id.val()) {
                *string existing_id = mtask_operation_ids{getOperationKey(owner, operation_id)};
                if (existing_id.val() && mtasks{existing_id}) {
                    return mtasks{existing_id};
                }
            }
            string owner_key = owner ?? "";
            int owner_count = 0;
            foreach hash<McpTaskInfo> existing in (mtasks.iterator()) {
                if ((existing.owner ?? "") == owner_key) {
                    ++owner_count;
                }
            }
            if (owner_count >= maxModernTasksPerCaller) {
                throw "MCP-TASK-ERROR", sprintf("Maximum concurrent tasks per caller (%d) exceeded",
                    maxModernTasksPerCaller);
            }
            if (mtasks.size() >= maxModernTasks) {
                throw "MCP-TASK-ERROR", sprintf("Maximum concurrent tasks (%d) exceeded",
                    maxModernTasks);
            }
            mtasks{taskId} = task;
            if (operation_id.val()) {
                mtask_operation_ids{getOperationKey(owner, operation_id)} = taskId;
            }
        }
        return NOTHING;
    }

    #! Runs a modern task's tool call, honoring input requests and cancellation
    private executeModernTask(string taskId, hash<McpToolInfo> info, hash<auto> cx) {
        *hash<McpTaskInfo> task = getModernTask(taskId);
        if (!task || task.cancelled) {
            return;
        }
        # an error of the tool is logged where it is raised (see makeToolCall()), and not again here
        hash<auto> scope = enterClientErrorScope();
        on_exit exitClientErrorScope(scope);
        try {
            hash<McpToolCallContext> call_info = <McpToolCallContext>{
                "name": info.name,
                "description": info.description,
                "arguments": task.params.arguments,
                "cx": cx,
                "handler": self,
                "inputResponses": task.inputResponses,
                "requestState": task.requestState,
            };
            McpCallContextHelper mcch = enterCallContext(call_info, <McpCallCancelScopeInfo>{
                "key": "m:" + taskId,
                "kind": "m",
                "taskId": taskId,
            });
            hash<auto> result = makeToolCall(info, task.params, call_info);
            setModernTaskResult(taskId, McpTaskStatus::Completed, result);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == InputRequiredException) {
                # the tool needs client input: park the requests and wait for tasks/update
                setModernTaskInputRequired(taskId, ex.arg);
                return;
            }
            # an error of the tool is as formatToolError() gives it (see makeToolCall()); the client gets it with
            # tasks/get masked and bounded; the original, with its location, is in the server log, logged once
            # (qore#9312, qore#9390). Record the terminal state before logging so a logger appender lock in a
            # cancelled thread cannot prevent the task from leaving the "working" state (Refs #10170).
            hash<auto> ce = defer_thread_cancel(hash<auto> sub () {
                return McpServerHandler::getSafeClientError(ex);
            });
            setModernTaskResult(taskId, McpTaskStatus::Failed, NOTHING, {
                "code": JRE_InternalError,
                "message": sprintf("%s: %s", ce.err, ce.desc),
            });
            if (!clientErrorLogged(scope, ex)) {
                try {
                    logClientError("tasks/get", info.name, ex);
                } catch () {
                    # ignore logging failure in a cancelled thread
                }
            }
            if (ex.err == "THREAD-CANCELLED") {
                rethrow;
            }
        }
    }

    #! Returns a modern task by ID
    private *hash<McpTaskInfo> getModernTask(string taskId) {
        AutoReadLock al(rwl);
        return mtasks{taskId};
    }

    #! Returns a modern task by its idempotency key
    /** @param operation_id the caller's idempotency key scoped to the owner identity of the caller (see
        @ref getTaskOwner()); it is not the key as the client sent it, so the keys of other callers are not seen

        @return the task, or @ref nothing if there is none; the caller also checks that the request may access the
        task (see @ref isTaskOwner() and @ref mcpserverhandler_task_owner)
    */
    private *hash<McpTaskInfo> getModernTaskByOperationId(string operation_id) {
        AutoReadLock al(rwl);
        *string taskId = mtask_operation_ids{operation_id};
        return taskId.val() ? mtasks{taskId} : NOTHING;
    }

    #! Returns the modern task of the request for its idempotency key, if the request may access it
    private:internal *hash<McpTaskInfo> getOwnedModernTaskByOperationId(hash<auto> cx, string operation_id) {
        *hash<McpTaskInfo> task = getModernTaskByOperationId(getOperationKey(getTaskOwner(cx), operation_id));
        return task && callerOwnsTask(cx, task) ? task : NOTHING;
    }

    #! Records a modern task's terminal state
    private setModernTaskResult(string taskId, string status, *hash<auto> result,
            *hash<auto> error_info) {
        bool updated = defer_thread_cancel(bool sub () {
            AutoWriteLock al(rwl);
            if (!mtasks{taskId}) {
                return False;
            }
            # a cancelled task keeps its terminal cancelled state even if the tool returns
            if (mtasks{taskId}.status == McpTaskStatus::Cancelled) {
                return False;
            }
            mtasks{taskId}.status = status;
            mtasks{taskId}.result = result;
            mtasks{taskId}.error = error_info;
            mtasks{taskId}.lastUpdatedAt = now_us();
            remove mtasks{taskId}.inputRequests;
            return True;
        });
        if (updated) {
            notifyTaskStatus(taskId);
        }
    }

    #! Moves a modern task to \c input_required and records what it is waiting for
    private setModernTaskInputRequired(string taskId, *hash<auto> info) {
        bool updated = defer_thread_cancel(bool sub () {
            AutoWriteLock al(rwl);
            if (!mtasks{taskId} || mtasks{taskId}.status == McpTaskStatus::Cancelled) {
                return False;
            }
            mtasks{taskId}.status = McpTaskStatus::InputRequired;
            mtasks{taskId}.inputRequests = info.inputRequests;
            mtasks{taskId}.requestState = info.state;
            mtasks{taskId}.lastUpdatedAt = now_us();
            return True;
        });
        if (updated) {
            notifyTaskStatus(taskId);
        }
    }

    #! Delivers a task status notification to the subscribed modern streams of the owner of the task
    /** A stream gets the notification only if the request that opened it may access the task (see
        @ref isTaskOwner()): the notification carries the result of the task.
    */
    private notifyTaskStatus(string taskId) {
        # Reading the task/subscription maps and queuing SSE notifications via stream.notify() (which only
        # enqueues to the async SSE stream without socket I/O or waiting) must succeed in a cancelled thread
        # so subscribed clients still receive the terminal status notification (Refs #10170).
        defer_thread_cancel(sub () {
            *hash<McpTaskInfo> task = getModernTask(taskId);
            if (!task) {
                return;
            }
            hash<auto> params = getModernTaskResponse(task);
            list<McpSubscriptionStream> streams;
            {
                McpHandlerReadLockHelper al(rwl);
                streams = map $1, submap.iterator();
            }
            foreach McpSubscriptionStream stream in (streams) {
                if (!stream.wants("tasksStatus") || !callerOwnsTask(stream.getSubscriberContext(), task)) {
                    continue;
                }
                try {
                    stream.notify("tasksStatus", params);
                } catch (hash<ExceptionInfo> ex) {
                    try {
                        error("error delivering %y to subscription %y: %s", "tasksStatus",
                            stream.getSubscriptionId(), http_get_masked_exception_string(ex));
                    } catch () {
                    }
                }
            }
        });
    }

    #! Returns the \c CreateTaskResult for a modern task
    private hash<auto> makeCreateTaskResult(hash<McpTaskInfo> task) {
        return {
            "resultType": McpResultType::Task,
            "task": getModernTaskResponse(task),
        };
    }

    #! Returns the wire representation of a modern task
    /** The tasks extension names the lifetime and polling fields \c ttlMs and
        \c pollIntervalMs; the session-scoped API used by earlier protocol versions called them
        \c ttl and \c pollInterval.
    */
    private hash<auto> getModernTaskResponse(hash<McpTaskInfo> task) {
        hash<auto!> rv = {
            "taskId": task.taskId,
            "status": task.status,
            "createdAt": task.createdAt.format("YYYY-MM-DDTHH:mm:SS.usZ"),
            "lastUpdatedAt": task.lastUpdatedAt.format("YYYY-MM-DDTHH:mm:SS.usZ"),
            "ttlMs": task.ttl,
            "pollIntervalMs": task.pollInterval,
        };
        if (task.statusMessage.val()) {
            rv.statusMessage = task.statusMessage;
        }
        if (task.clientOperationId.val()) {
            rv.clientOperationId = task.clientOperationId;
        }
        if (task.inputRequests) {
            rv.inputRequests = task.inputRequests;
        }
        switch (task.status) {
            case McpTaskStatus::Completed:
                rv.result = task.result;
                break;
            case McpTaskStatus::Failed:
                rv.error = task.error;
                break;
        }
        return rv;
    }

    #! Handle a modern \c tasks/get request
    private hash<auto> modernTasksGet(hash<auto> cx, *hash<auto> params) {
        hash<McpTaskInfo> task = requireOwnedModernTask(cx, params.taskId);
        return getModernTaskResponse(task);
    }

    #! Handle a modern \c tasks/update request
    /** Accepts \c inputResponses keyed to the task's outstanding \c inputRequests and resumes
        execution.  Responses for unknown or already-satisfied keys are ignored.
    */
    private hash<auto> modernTasksUpdate(hash<auto> cx, *hash<auto> params) {
        hash<McpTaskInfo> task = requireOwnedModernTask(cx, params.taskId);
        if (params.inputResponses.typeCode() != NT_HASH) {
            return {};
        }
        if (task.status != McpTaskStatus::InputRequired) {
            # nothing is outstanding: ignore the responses rather than failing the request
            return {};
        }

        # the tool is looked up as for the first run of the task, with the context of its creator (qore#10176)
        *hash<McpToolInfo> info = findToolForCall(task.creatorContext ?? cx, task.params.name);
        if (!info) {
            throw "MCP-TASK-ERROR", sprintf("tool %y is no longer registered",
                task.params.name), JRE_InvalidParams;
        }
        *hash<auto> prev_input_requests;
        *hash<auto> prev_input_responses;
        {
            AutoWriteLock al(rwl);
            if (!mtasks{params.taskId} || mtasks{params.taskId}.status != McpTaskStatus::InputRequired) {
                return {};
            }
            prev_input_requests = mtasks{params.taskId}.inputRequests;
            prev_input_responses = mtasks{params.taskId}.inputResponses;
            mtasks{params.taskId}.inputResponses =
                (prev_input_responses ?? {}) + params.inputResponses;
            mtasks{params.taskId}.status = McpTaskStatus::Working;
            mtasks{params.taskId}.lastUpdatedAt = now_us();
            remove mtasks{params.taskId}.inputRequests;
        }
        # the task runs again with the context of its creator, not of the request that gave the input
        try {
            background self.executeModernTask(params.taskId, info, task.creatorContext ?? cx);
        } catch (hash<ExceptionInfo> ex) {
            {
                AutoWriteLock al(rwl);
                if (mtasks{params.taskId} && mtasks{params.taskId}.status == McpTaskStatus::Working) {
                    mtasks{params.taskId}.status = McpTaskStatus::InputRequired;
                    mtasks{params.taskId}.inputRequests = prev_input_requests;
                    if (exists prev_input_responses) {
                        mtasks{params.taskId}.inputResponses = prev_input_responses;
                    } else {
                        remove mtasks{params.taskId}.inputResponses;
                    }
                    mtasks{params.taskId}.lastUpdatedAt = now_us();
                }
            }
            rethrow;
        }
        return {};
    }

    #! Handle a modern \c tasks/cancel request
    private hash<auto> modernTasksCancel(hash<auto> cx, *hash<auto> params) {
        requireOwnedModernTask(cx, params.taskId);
        bool cancelled;
        {
            AutoWriteLock al(rwl);
            if (!mtasks{params.taskId}) {
                return {};
            }
            mtasks{params.taskId}.cancelled = True;
            switch (mtasks{params.taskId}.status) {
                case McpTaskStatus::Completed:
                case McpTaskStatus::Failed:
                    # terminal already: cancellation is a no-op
                    break;
                default:
                    mtasks{params.taskId}.status = McpTaskStatus::Cancelled;
                    mtasks{params.taskId}.statusMessage = params.reason;
                    mtasks{params.taskId}.lastUpdatedAt = now_us();
                    remove mtasks{params.taskId}.inputRequests;
                    cancelled = True;
                    break;
            }
        }
        if (cancelled) {
            callCancelHandlers(("m:" + params.taskId,), params.reason ?? "Cancelled by client");
        }
        notifyTaskStatus(params.taskId);
        return {};
    }

    #! Returns a modern task by ID or raises an invalid-parameter error
    /** This method does not check the owner of the task: the handler calls it for every task operation and then
        checks that the request may access the task (see @ref isTaskOwner()); a task of another owner gets exactly
        the same error as a task ID that does not exist.

        @param taskId the task ID from the request

        @return the task

        @throw MCP-TASK-ERROR the task ID is missing, or there is no task with the ID
    */
    private hash<McpTaskInfo> requireModernTask(auto taskId) {
        if (taskId.typeCode() != NT_STRING || !taskId.val()) {
            throw "MCP-TASK-ERROR", "Missing required parameter: taskId", JRE_InvalidParams;
        }
        *hash<McpTaskInfo> task = getModernTask(taskId);
        if (!task) {
            throwModernTaskNotFound(taskId);
        }
        return task;
    }

    #! Returns a modern task that the request may access, or raises the error for an unknown task ID
    /** A task of another owner gets exactly the same error as a task ID that does not exist.
    */
    private:internal hash<McpTaskInfo> requireOwnedModernTask(hash<auto> cx, auto taskId) {
        hash<McpTaskInfo> task = requireModernTask(taskId);
        if (!callerOwnsTask(cx, task)) {
            throwModernTaskNotFound(taskId);
        }
        return task;
    }

    #! Raises the error for a modern task ID that does not exist or that the request may not access
    private:internal static nothing throwModernTaskNotFound(auto taskId) {
        throw "MCP-TASK-ERROR", sprintf("Task %y not found", taskId), JRE_InvalidParams;
    }

    #! Removes modern tasks whose terminal state has outlived their TTL
    /** @return the number of tasks removed
    */
    int cleanupExpiredModernTasks() {
        date now = now_us();
        list<string> expired = ();
        AutoWriteLock al(rwl);
        foreach string tid in (keys mtasks) {
            hash<McpTaskInfo> task = mtasks{tid};
            switch (task.status) {
                case McpTaskStatus::Completed:
                case McpTaskStatus::Failed:
                case McpTaskStatus::Cancelled:
                    if ((now - task.lastUpdatedAt).durationMilliseconds() > task.ttl) {
                        expired += tid;
                    }
                    break;
            }
        }
        foreach string tid in (expired) {
            # the key is removed only if it names this task: a request that could not access this task can have
            # stored a newer task with the key (qore#10176)
            if (mtasks{tid}.clientOperationId.val()) {
                string key = getOperationKey(mtasks{tid}.owner, mtasks{tid}.clientOperationId);
                if (mtask_operation_ids{key} == tid) {
                    remove mtask_operation_ids{key};
                }
            }
            remove mtasks{tid};
        }
        return expired.size();
    }

    #! Returns the number of tracked modern tasks
    int getModernTaskCount() {
        AutoReadLock al(rwl);
        return mtasks.size();
    }

    #! Modified toolsCallIntern to support task-based execution
    private *hash<auto> toolsCallIntern(hash<auto> cx, *hash<auto> params) {
        # The tasks extension is session-free, so a modern request is answered entirely from
        # the modern task store and never reaches the session-scoped one below.  A modern
        # request carries no session, so falling through would fail the call instead of
        # running it; every other task method routes modern requests away for the same reason.
        # The tool that runs is the one whose Mcp-Param-* headers were checked: a modern call looks its tool up once
        # (qore#10176)
        *hash<McpToolInfo> info;
        if (cx.mcp_modern) {
            info = findToolForRequest(cx, params.name);
            if (!info) {
                throw "MCP-SERVER-ARG-ERROR", sprintf("Tool %y is unknown; known tools: %y",
                    params.name, getKnownToolNames(cx)), JRE_InvalidParams;
            }
            # a client that sent the task augmentation asked for task execution explicitly;
            # with no augmentation the server's own policy decides
            if (exists getTaskAugmentation(params)) {
                checkTaskAugmentationAllowed(cx, info);
                return toolsCallAsModernTask(cx, info, params);
            }
            if (shouldCreateTask(cx, info, params)) {
                return toolsCallAsModernTask(cx, info, params);
            }
        } else {
            # Check if this should be a task-based call.  The standard MCP
            # 2025-11-25 shape is params.task; params._meta.task is accepted only
            # for backwards compatibility.  An augmentation with no options is an empty
            # hash, which is false but not missing, so test for existence.
            *hash<auto> task_params = getTaskAugmentation(params);
            if (exists task_params) {
                # Pass the requestId from context for cancellation tracking
                return toolsCallAsTask(cx, params, task_params, cx.jsonid);
            }
        }

        if (!cx.mcp_modern) {
            info = findToolForCall(cx, params.name);
            if (!info) {
                throw "MCP-SERVER-ARG-ERROR", sprintf("Tool %y is unknown; known tools: %y", params.name,
                    getKnownToolNames(cx));
            }
        }
        hash<auto> mrtr = cx.mcp_modern ? getMrtrRetryContext(cx, "tools/call", params) : {};
        hash<McpToolCallContext> call_info = <McpToolCallContext>{
            "name": info.name,
            "description": info.description,
            "sid": cx.mcp_session,
            "arguments": params.arguments,
            "cx": cx,
            "handler": self,
            "inputResponses": mrtr.inputResponses,
            "requestState": mrtr.requestState,
        };
        # Track this synchronous request for cancellation support, before its call context opens so that a cancel
        # recorded for it is seen by the context
        *string active_rid = beginActiveRequest(cx);
        on_exit endActiveRequest(cx, active_rid);
        McpCallContextHelper mcch = enterCallContext(call_info, getRequestCancelScope(cx));

        return makeToolCall(info, params, call_info);
    }

    #! Executes a tool call as a background task
    private hash<auto> toolsCallAsTask(hash<auto> cx, *hash<auto> params,
            *hash<auto> task_params, *auto requestId) {
        if (!cx.mcp_session.val()) {
            throw "MCP-SESSION-ERROR", "No session ID for task-based call";
        }
        string sessionId = cx.mcp_session;

        *hash<McpToolInfo> info = findToolForCall(cx, params.name);
        if (!info) {
            throw "MCP-SERVER-ARG-ERROR", sprintf("Tool %y is unknown; known tools: %y", params.name,
                getKnownToolNames(cx));
        }

        *string clientOperationId = getClientOperationId(params);
        if (clientOperationId.val()) {
            if (*hash<McpTaskInfo> existing =
                    getOwnedTaskByClientOperationId(cx, sessionId, clientOperationId)) {
                return {
                    "task": getTaskResponse(existing),
                };
            }
        }

        # Create the task with the requestId for cancellation tracking; a request with the same key that stored its
        # task after the lookup above gives its task to this one, if the lookup, asked again outside the lock, gives
        # it to this request (qore#10176)
        *string owner = getTaskOwner(cx);
        *hash<auto> outer_create_task = remove _mcp_create_task;
        on_exit _mcp_create_task = outer_create_task;
        _mcp_create_task = {"reuse": True};
        hash<McpTaskInfo> task = createTask(sessionId, "tools/call", params, getTaskTtl(task_params), requestId,
            clientOperationId, owner);
        if (_mcp_create_task.existing) {
            *hash<McpTaskInfo> owned = getOwnedTaskByClientOperationId(cx, sessionId, clientOperationId);
            if (owned.taskId == task.taskId) {
                return {
                    "task": getTaskResponse(owned),
                };
            }
            # a task that the request may not access is not given to it, and the request gets a task of its own, as
            # when the lookup above does not give it the task
            _mcp_create_task = {"reuse": False};
            task = createTask(sessionId, "tools/call", params, getTaskTtl(task_params), requestId,
                clientOperationId, owner);
        }

        # Start background execution
        try {
            background self.executeToolInBackground(sessionId, task.taskId, info, params, cx);
        } catch (hash<ExceptionInfo> ex) {
            try {
                if (clientOperationId.val()) {
                    string op_key = getOperationKey(owner, clientOperationId);
                    AutoWriteLock al(rwl);
                    if (smap{sessionId}.taskOperationIds{op_key} == task.taskId) {
                        remove smap{sessionId}.taskOperationIds{op_key};
                    }
                }
                clearRequestCancellation(sessionId, requestId);
                logClientError("tasks/result", info.name, ex);
                reportTaskResult(sessionId, task.taskId, NOTHING, McpServerHandler::getSafeClientError(ex));
            } catch () {
            }
            rethrow;
        }

        # Return task info
        return {
            "task": getTaskResponse(task),
        };
    }

    #! Executes a tool in the background and sets the task result
    private executeToolInBackground(string sessionId, string taskId, hash<McpToolInfo> info, hash<auto> params,
            hash<auto> cx) {
        # the JSON-RPC request ID, which notifications/cancelled names (cx.id is the ID of the HTTP connection)
        *auto requestId = cx.jsonid;
        # the task's cancel state for its request ID ends with it
        on_exit clearRequestCancellation(sessionId, requestId);
        # an error of the tool is logged where it is raised (see makeToolCall()), and not again here
        hash<auto> scope = enterClientErrorScope();
        on_exit exitClientErrorScope(scope);
        try {
            hash<McpToolCallContext> call_info = <McpToolCallContext>{
                "name": info.name,
                "description": info.description,
                "sid": sessionId,
                "arguments": params.arguments,
                "cx": cx,
                "handler": self,
            };
            McpCallContextHelper mcch = enterCallContext(call_info, <McpCallCancelScopeInfo>{
                "key": "t:" + sessionId + ":" + taskId,
                "kind": "t",
                "sid": sessionId,
                "requestId": exists requestId ? requestId.toString() : NOTHING,
                "taskId": taskId,
            });

            # Check if cancelled before starting
            *hash<McpTaskInfo> task = getTaskInfo(sessionId, taskId);
            if (!task || task.cancelled) {
                return;
            }

            hash<auto> result = makeToolCall(info, params, call_info);
            reportTaskResult(sessionId, taskId, result);
        } catch (hash<ExceptionInfo> ex) {
            # an error of the tool is as formatToolError() gives it (see makeToolCall()); the client gets it with
            # tasks/result masked and bounded; the original, with its location, is in the server log, logged once
            # (qore#9312, qore#9390). Record the terminal state before logging so a logger appender lock in a
            # cancelled thread cannot prevent the task from leaving the "working" state (Refs #10170).
            hash<auto> ce = defer_thread_cancel(hash<auto> sub () {
                return McpServerHandler::getSafeClientError(ex);
            });
            reportTaskResult(sessionId, taskId, NOTHING, ce);
            if (!clientErrorLogged(scope, ex)) {
                try {
                    logClientError("tasks/result", info.name, ex);
                } catch () {
                    # ignore logging failure in a cancelled thread
                }
            }
            if (ex.err == "THREAD-CANCELLED") {
                rethrow;
            }
        }
    }

    private setupMethods() {
        addMethods((
            {
                "name": "^server/discover$",
                "text": "server/discover",
                "function": \serverDiscover(),
                "help": "MCP server capability, identity, and protocol version discovery",
                "include_context": True,
            },
            {
                "name": "^subscriptions/listen$",
                "text": "subscriptions/listen",
                "function": \subscriptionsListen(),
                "help": "Open a long-lived server-to-client notification stream",
                "include_context": True,
            },
            {
                "name": "^tasks/update$",
                "text": "tasks/update",
                "function": \tasksUpdate(),
                "help": "Provide requested input to a task awaiting it",
                "include_context": True,
            },
            {
                "name": "^initialize$",
                "text": "initialize",
                "function": \initialize(),
                "help": "MCP server initialization request handler",
                "include_context": True,
            },
            {
                "name": "^ping$",
                "text": "ping",
                "function": \ping(),
                "help": "MCP server client ping",
                "include_context": True,
            },
            {
                "name": "^notifications/initialized$",
                "text": "notifications/initialized",
                "function": \initialized(),
                "help": "MCP server client initialized notification",
                "include_context": True,
            },
            {
                "name": "^tools/list$",
                "text": "tools/list",
                "function": \toolsList(),
                "help": "MCP server list available tools",
                "include_context": True,
            },
            {
                "name": "^tools/call$",
                "text": "tools/call",
                "function": \toolsCall(),
                "help": "MCP server call tool",
                "include_context": True,
            },
            {
                "name": "^resources/list$",
                "text": "resources/list",
                "function": \resourcesList(),
                "help": "MCP server list available resources",
                "include_context": True,
            },
            {
                "name": "^resources/read$",
                "text": "resources/read",
                "function": \resourcesRead(),
                "help": "MCP server read resource content",
                "include_context": True,
            },
            {
                "name": "^prompts/list$",
                "text": "prompts/list",
                "function": \promptsList(),
                "help": "MCP server list available prompts",
                "include_context": True,
            },
            {
                "name": "^prompts/get$",
                "text": "prompts/get",
                "function": \promptsGet(),
                "help": "MCP server get prompt messages",
                "include_context": True,
            },
            {
                "name": "^notifications/cancelled$",
                "text": "notifications/cancelled",
                "function": \cancelRequest(),
                "help": "Try to cancel an in-progress request",
                "include_context": True,
            },
            {
                "name": "^completion/complete$",
                "text": "completion/complete",
                "function": \completionComplete(),
                "help": "MCP server autocompletion for prompts and resources",
                "include_context": True,
            },
            {
                "name": "^logging/setLevel$",
                "text": "logging/setLevel",
                "function": \loggingSetLevel(),
                "help": "Set the logging level for the server",
                "include_context": True,
            },
            # Task API methods
            {
                "name": "^tasks/get$",
                "text": "tasks/get",
                "function": \tasksGet(),
                "help": "Get task status by ID",
                "include_context": True,
            },
            {
                "name": "^tasks/result$",
                "text": "tasks/result",
                "function": \tasksResult(),
                "help": "Block until task completes and return result",
                "include_context": True,
            },
            {
                "name": "^tasks/cancel$",
                "text": "tasks/cancel",
                "function": \tasksCancel(),
                "help": "Cancel a running task",
                "include_context": True,
            },
            {
                "name": "^tasks/list$",
                "text": "tasks/list",
                "function": \tasksList(),
                "help": "List all tasks for session",
                "include_context": True,
            },
            # Resource subscription methods
            {
                "name": "^resources/subscribe$",
                "text": "resources/subscribe",
                "function": \resourcesSubscribe(),
                "help": "Subscribe to resource updates",
                "include_context": True,
            },
            {
                "name": "^resources/unsubscribe$",
                "text": "resources/unsubscribe",
                "function": \resourcesUnsubscribe(),
                "help": "Unsubscribe from resource updates",
                "include_context": True,
            },
            {
                "name": "^resources/templates/list$",
                "text": "resources/templates/list",
                "function": \resourcesTemplatesList(),
                "help": "List resource templates",
                "include_context": True,
            },
        ));
    }
}
}

namespace Priv {
hashdecl McpSessionInfo {
    # Session ID
    string session;

    # Active SSE connections; first is always primary
    hash<string, McpServerConnection> ssemap;

    # Last activity timestamp
    date last_activity;

    # The owner identity of the request that opened the session (see McpServerHandler::getSessionOwner())
    *string owner;

    # True once the owner has been recorded; it is recorded only once
    bool ownerBound = False;

    # Active tasks: taskId -> task info
    hash<string, hash<McpTaskInfo>> tasks;

    # Caller idempotency keys: owner-scoped key -> taskId
    hash<string, string> taskOperationIds;

    # Resource subscriptions: uri -> subscription info
    hash<string, hash<McpResourceSubscription>> subscriptions;

    # Pending server-to-client requests: requestId -> pending request info
    hash<string, hash<McpPendingRequest>> pendingRequests;

    # Active cancellations: requestId -> cancellation info
    hash<string, hash<McpCancellationInfo>> cancellations;

    # Active synchronous request IDs (for cancellation tracking)
    hash<string, bool> activeRequests;

    # Client capabilities from initialize
    *hash<auto> clientCapabilities;

    # Logging level set by the client
    *string logLevel;
}

thread_local *hash<McpToolCallContext> _mcp_call_context;

#! Structured \c data for the JSON-RPC error currently being raised
/** JsonRpcHandler can only carry a code and a message out of an exception, but some MCP errors
    (notably \c MissingRequiredClientCapabilityError) must also carry a \c data member.  The throwing code
    parks the data here and McpServerHandler::decorateModernResponse() picks it up while
    building the response; both run on the request's thread.
*/
thread_local *hash<auto> _mcp_error_data;

#! Memoizes type descriptions for the duration of a single tool input-schema traversal
/** Keyed by type object identity and name; without this, a type object shared by multiple parents in a type DAG has
    its description rebuilt once per path, which is exponential in the depth of the graph
*/
thread_local hash<string, hash<auto!>> _mcp_tdmap;

#! Counts cycle truncations during a type-description traversal, so that path-dependent results are not memoized
thread_local int _mcp_tdtrunc;

#! The definitions of the shared and recursive types of a tool input schema being built
hashdecl McpSchemaDefinitionState {
    #! The identities of the types, if the schema is built from a type
    *DataTypeIdentities identities;
    #! The number of references to each type with fields, by its identity
    hash<string, int> counts = {};
    #! The name of the definition of each type described in "$defs", by its identity
    hash<string, string> names = {};
    #! The names of the definitions in use
    hash<string, bool> taken = {};
    #! The identities of the types whose definitions are built
    hash<string, bool> started = {};
    #! The definitions, by name
    hash<string, hash<auto>> defs = {};
    #! The type table of the type description being described, if it has one
    *hash<string, hash<auto>> graph;
}

#! The definitions of the shared and recursive types of the tool input schema being built in this thread
thread_local *hash<McpSchemaDefinitionState> _mcp_tddefs;
#! The request of the call context current in this thread, for its cancel handlers
thread_local *hash<McpCallCancelScopeInfo> _mcp_cancel_scope;
#! The session that initialize() created for the request that this thread handles (qore#10176)
thread_local *string _mcp_init_session;
#! The tool that the check of the headers of the request that this thread handles found: \c name, and \c info or
#! the exception of the lookup (\c ex) (qore#10176)
thread_local *hash<auto> _mcp_call_tool;
#! Whether createTask() returns the task that the idempotency key names (\c reuse), and whether it did
#! (\c existing), for the request that this thread handles (qore#10176)
thread_local *hash<auto> _mcp_create_task;

class McpCallContextHelper {
    private {
        *hash<McpToolCallContext> old;
        *hash<McpCallCancelScopeInfo> old_scope;
        *McpCallCancelRegistry registry;
        *hash<McpCallCancelScopeInfo> scope;
        *code end_waiting;
    }

    #! Makes the call context current in this thread
    /** @param call_info the call context
        @param registry the handler's cancel registry, when the request can be cancelled
        @param scope the request, when it can be cancelled; its cancel handlers are removed when this object is
        destroyed
        @param end_waiting called when the end of the request must wait for its cancel handlers being called
    */
    constructor(hash<McpToolCallContext> call_info, *McpCallCancelRegistry registry,
            *hash<McpCallCancelScopeInfo> scope, *code end_waiting) {
        if (registry && scope) {
            registry.begin(scope.key);
            self.registry = registry;
            self.scope = scope;
            self.end_waiting = end_waiting;
        }
        old = _mcp_call_context;
        old_scope = _mcp_cancel_scope;
        _mcp_call_context = call_info;
        # a context of a request that cannot be cancelled has no scope, also when nested in one that has
        _mcp_cancel_scope = self.scope;
    }

    destructor() {
        _mcp_call_context = old;
        _mcp_cancel_scope = old_scope;
        if (scope) {
            registry.end(scope.key, end_waiting);
        }
    }

    static *hash<McpCallCancelScopeInfo> getCancelScope() {
        return _mcp_cancel_scope;
    }

    static *hash<McpToolCallContext> get() {
        return _mcp_call_context;
    }

    #! Parks structured \c data for the JSON-RPC error currently being raised
    static setErrorData(*hash<auto> data) {
        _mcp_error_data = data;
    }


    #! Returns and clears the parked JSON-RPC error \c data
    static *hash<auto> takeErrorData() {
        *hash<auto> rv = _mcp_error_data;
        remove _mcp_error_data;
        return rv;
    }
}
}
