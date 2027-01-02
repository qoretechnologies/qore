# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file A2aClient.qc @brief A2A Client class implementation

/*  A2aClient.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %A2aClient namespace holds all public definitions in the %A2aClient module
public namespace A2aClient {

#! A2A task state enum
/** The values are the A2A v0.3 wire representation; use
    @ref A2aClient::a2aTranslateTaskStateToV10() "a2aTranslateTaskStateToV10()" to convert them to the v1.0
    \c TASK_STATE_* form.

    @since json 1.11
*/
public enum A2aTaskState : string {
    #! Task has been submitted and acknowledged but is not yet being processed
    Submitted = "submitted",
    #! Task is currently being processed
    Working = "working",
    #! Task requires additional user input
    InputRequired = "input-required",
    #! Task requires authentication
    AuthRequired = "auth-required",
    #! Task completed successfully
    /** This is a terminal state
    */
    Completed = "completed",
    #! Task failed with an error
    /** This is a terminal state
    */
    Failed = "failed",
    #! Task was canceled
    /** This is a terminal state
    */
    Canceled = "canceled",
    #! Task was rejected by the agent
    /** This is a terminal state
    */
    Rejected = "rejected",
    #! Task is in an unknown or indeterminate state
    Unknown = "unknown",

    #! Task has been submitted and acknowledged but is not yet being processed
    /** @deprecated Use @ref A2aTaskState::Submitted instead; this alias previously had the non-conformant wire
        value \c "pending", which no A2A peer accepts
    */
    Pending = "submitted",
    #! Task is currently being processed
    /** @deprecated Use @ref A2aTaskState::Working instead; this alias previously had the non-conformant wire
        value \c "active", which no A2A peer accepts
    */
    Active = "working",
}

#! The A2A v0.3 task states that are terminal
/** A task in one of these states accepts no further messages and any stream for it must be closed.

    @since A2aClient 1.0
*/
public const A2aTerminalTaskStatesV03 = {
    A2aTaskState::Completed: True,
    A2aTaskState::Failed: True,
    A2aTaskState::Canceled: True,
    A2aTaskState::Rejected: True,
};

#! The A2A v1.0 task states that are terminal
/** @since A2aClient 1.0
*/
public const A2aTerminalTaskStatesV10 = {
    "TASK_STATE_COMPLETED": True,
    "TASK_STATE_FAILED": True,
    "TASK_STATE_CANCELED": True,
    "TASK_STATE_REJECTED": True,
};

#! A2A message role enum
/** @since json 1.11
*/
public enum A2aMessageRole : string {
    #! Message from the user
    User = "user",
    #! Message from the agent
    Agent = "agent",
}

#! A2A part type enum
/** @since json 1.11
*/
public enum A2aPartType : string {
    #! Text content
    TextPart = "text",
    #! File content (inline or URI)
    FilePart = "file",
    #! Structured data content
    DataPart = "data",
}

#! A2A security scheme type enum
/** @since json 1.11
*/
public enum A2aSecuritySchemeType : string {
    #! API key authentication
    ApiKey = "apiKey",
    #! HTTP authentication (e.g. Bearer, Basic)
    Http = "http",
    #! OAuth 2.0
    OAuth2 = "oauth2",
    #! OpenID Connect
    OpenIdConnect = "openIdConnect",
    #! Mutual TLS
    MutualTls = "mutualTLS",
}

/** @defgroup a2a_error_codes A2A JSON-RPC Error Codes
    The error codes assigned by the A2A specification.  These values are identical in v0.3 and v1.0, except that
    \c -32008 and \c -32009 were added in v1.0.

    A2A-specific errors occupy the JSON-RPC implementation-defined server-error range (\c -32000 to \c -32099);
    protocol-level failures use the standard JSON-RPC codes instead (ex: \c -32602 for invalid parameters).

    @since A2aClient 1.0
*/
#/@{
#! The specified task ID does not correspond to an existing or accessible task
public const A2A_ERR_TASK_NOT_FOUND = -32001;

#! An attempt was made to cancel a task that is not in a cancelable state
public const A2A_ERR_TASK_NOT_CANCELABLE = -32002;

#! The client attempted to use push notifications but the agent does not support them
public const A2A_ERR_PUSH_NOTIFICATION_NOT_SUPPORTED = -32003;

#! The requested operation, or a specific aspect of it, is not supported by this agent
public const A2A_ERR_UNSUPPORTED_OPERATION = -32004;

#! A media type in the request is not supported by the agent or the invoked skill
public const A2A_ERR_CONTENT_TYPE_NOT_SUPPORTED = -32005;

#! The agent returned a response that does not conform to the specification for the method
public const A2A_ERR_INVALID_AGENT_RESPONSE = -32006;

#! The agent does not have an extended agent card configured
public const A2A_ERR_EXTENDED_CARD_NOT_CONFIGURED = -32007;

#! The client did not declare support for an extension the agent marks as required
/** @note added in A2A v1.0
*/
public const A2A_ERR_EXTENSION_SUPPORT_REQUIRED = -32008;

#! The A2A protocol version requested via the \c A2A-Version service parameter is not supported
/** @note added in A2A v1.0
*/
public const A2A_ERR_VERSION_NOT_SUPPORTED = -32009;

#! Maps each A2A error code to its specification error name
public const A2aErrorNameMap = {
    A2A_ERR_TASK_NOT_FOUND: "TaskNotFoundError",
    A2A_ERR_TASK_NOT_CANCELABLE: "TaskNotCancelableError",
    A2A_ERR_PUSH_NOTIFICATION_NOT_SUPPORTED: "PushNotificationNotSupportedError",
    A2A_ERR_UNSUPPORTED_OPERATION: "UnsupportedOperationError",
    A2A_ERR_CONTENT_TYPE_NOT_SUPPORTED: "ContentTypeNotSupportedError",
    A2A_ERR_INVALID_AGENT_RESPONSE: "InvalidAgentResponseError",
    A2A_ERR_EXTENDED_CARD_NOT_CONFIGURED: "ExtendedAgentCardNotConfiguredError",
    A2A_ERR_EXTENSION_SUPPORT_REQUIRED: "ExtensionSupportRequiredError",
    A2A_ERR_VERSION_NOT_SUPPORTED: "VersionNotSupportedError",
};
#/@}

#! The specified task ID does not correspond to an existing or accessible task
/** @note Before the initial release this constant had the value \c -32002, which the A2A specification assigns to
    \c TaskNotCancelableError; it now carries the conformant \c TaskNotFoundError code
*/
public const A2A_ERR_NOT_FOUND = A2A_ERR_TASK_NOT_FOUND;

#! An operation was attempted that conflicts with the task's current state
/** @note Before the initial release this constant had the value \c -32003, which the A2A specification assigns to
    \c PushNotificationNotSupportedError; it now carries the conformant \c TaskNotCancelableError code
*/
public const A2A_ERR_CONFLICT = A2A_ERR_TASK_NOT_CANCELABLE;

#! The parameters provided for the method are invalid
/** The A2A specification does not assign a code for invalid parameters; the standard JSON-RPC
    \c "Invalid params" code is used.

    @note Before the initial release this constant had the value \c -32004, which the A2A specification assigns to
    \c UnsupportedOperationError
*/
public const A2A_ERR_INVALID_ARGUMENT = -32602;

#! Authorization failed
/** @deprecated This is not an A2A protocol error; authorization failures are signaled with HTTP status codes
    (\c 401 and \c 403) as described in section 7 of the A2A specification.  The value was moved out of the
    range the specification assigns so that it can no longer be mistaken for an A2A error.
*/
public const A2A_ERR_UNAUTHORIZED = -32000;

#! Access to the resource is forbidden
/** @deprecated This is not an A2A protocol error; see @ref A2A_ERR_UNAUTHORIZED.  Before the initial release this
    constant had the value \c -32001, which the A2A specification assigns to \c TaskNotFoundError.
*/
public const A2A_ERR_FORBIDDEN = -32010;

#! The service is unavailable
/** @deprecated This is not an A2A protocol error; see @ref A2A_ERR_UNAUTHORIZED.  Before the initial release this
    constant had the value \c -32005, which the A2A specification assigns to \c ContentTypeNotSupportedError.
*/
public const A2A_ERR_SERVICE_UNAVAILABLE = -32011;

#! The request timed out
/** @deprecated This is not an A2A protocol error; see @ref A2A_ERR_UNAUTHORIZED.  Before the initial release this
    constant had the value \c -32006, which the A2A specification assigns to \c InvalidAgentResponseError.
*/
public const A2A_ERR_REQUEST_TIMEOUT = -32012;

#! Valid task state transitions
public const A2aValidTransitions = {
    A2aTaskState::Submitted: {
        A2aTaskState::Working: True,
        A2aTaskState::Canceled: True,
        A2aTaskState::Rejected: True,
    },
    A2aTaskState::Working: {
        A2aTaskState::InputRequired: True,
        A2aTaskState::AuthRequired: True,
        A2aTaskState::Completed: True,
        A2aTaskState::Failed: True,
        A2aTaskState::Canceled: True,
    },
    A2aTaskState::InputRequired: {
        A2aTaskState::Working: True,
        A2aTaskState::Completed: True,
        A2aTaskState::Failed: True,
        A2aTaskState::Canceled: True,
    },
    A2aTaskState::AuthRequired: {
        A2aTaskState::Working: True,
        A2aTaskState::Completed: True,
        A2aTaskState::Failed: True,
        A2aTaskState::Canceled: True,
    },
};

#! A2A Agent Card information
public hashdecl A2aAgentCard {
    #! Agent name
    string name;

    #! Agent description
    *string description;

    #! Agent URL
    string url;

    #! Agent version
    *string version;

    #! Provider information
    *hash<auto> provider;

    #! Agent skills
    *list<hash<A2aAgentSkill>> skills;

    #! Agent capabilities
    *hash<A2aAgentCapabilities> capabilities;

    #! Security schemes
    *hash<auto> securitySchemes;

    #! Security requirements
    *list<auto> security;

    #! Default input MIME types
    *list<string> defaultInputModes;

    #! Default output MIME types
    *list<string> defaultOutputModes;

    #! Supported interfaces (v0.3 format, free-form)
    *hash<auto> interfaces;

    #! Whether the agent supports authenticated extended card
    *bool supportsAuthenticatedExtendedCard;

    #! Supported interfaces (v1.0 format)
    /** Each entry describes a protocol binding (JSONRPC, REST, gRPC) with its URL and version
    */
    *list<hash<A2aAgentInterface>> supportedInterfaces;

    #! Documentation URL
    *string documentationUrl;

    #! Icon URL
    *string iconUrl;
}

#! A2A Agent Skill information
public hashdecl A2aAgentSkill {
    #! Unique skill identifier
    string id;

    #! Human-readable skill name
    string name;

    #! Skill description
    *string description;

    #! Supported input MIME types
    *list<string> inputModes;

    #! Supported output MIME types
    *list<string> outputModes;

    #! Tags for categorization
    *list<string> tags;

    #! Example inputs/outputs
    *list<auto> examples;
}

#! A2A Agent Capabilities
public hashdecl A2aAgentCapabilities {
    #! Whether SSE streaming is supported
    *bool streaming;

    #! Whether push notifications are supported
    *bool pushNotifications;

    #! Whether extended agent card is supported
    *bool extendedAgentCard;

    #! Whether the agent exposes task status change history
    /** @since A2aClient 1.0
    */
    *bool stateTransitionHistory;

    #! The protocol extensions the agent supports
    /** @since A2aClient 1.0
    */
    *list<hash<A2aAgentExtension>> extensions;
}

#! A2A Agent Interface entry (v1.0)
/** Describes a protocol binding endpoint in the v1.0 agent card \c supportedInterfaces array
*/
public hashdecl A2aAgentInterface {
    #! Endpoint URL
    string url;

    #! Protocol binding type (e.g., \c "JSONRPC", \c "REST", \c "GRPC")
    string protocolBinding;

    #! Protocol version (e.g., \c "1.0", \c "0.3")
    string protocolVersion;

    #! Tenant identifier
    *string tenant;
}

#! A2A SendMessage configuration (v1.0)
/** Additional configuration for v1.0 \c SendMessage requests
*/
public hashdecl A2aSendMessageConfiguration {
    #! Accepted output MIME types
    *list<string> acceptedOutputModes;

    #! Number of history messages to include
    *int historyLength;

    #! If True, return immediately after task creation without waiting for completion
    *bool returnImmediately;

    #! Inline push notification configuration
    *hash<auto> taskPushNotificationConfig;
}

#! A2A Task information
public hashdecl A2aTask {
    #! Unique task identifier
    string id;

    #! Context identifier for grouping related tasks
    *string contextId;

    #! Current task status
    hash<A2aTaskStatus> status;

    #! Message history
    *list<hash<A2aMessage>> history;

    #! Task artifacts
    *list<hash<A2aArtifact>> artifacts;

    #! Task metadata
    *hash<auto> metadata;
}

#! A2A Task Status
public hashdecl A2aTaskStatus {
    #! Current state
    string state;

    #! Optional status message
    *hash<A2aMessage> message;

    #! Timestamp of the status update
    *string timestamp;
}

#! A2A Message
public hashdecl A2aMessage {
    #! Unique message identifier
    *string messageId;

    #! Message role: user or agent
    string role;

    #! Message parts
    list<hash<auto>> parts;

    #! Referenced task IDs
    *list<string> referenceTaskIds;

    #! Timestamp
    *string timestamp;

    #! Message metadata
    *hash<auto> metadata;

    #! Context identifier (v1.0: present on the message itself)
    *string contextId;

    #! Task identifier (v1.0: for multi-turn continuation)
    *string taskId;

    #! Extension URIs (v1.0)
    *list<string> extensions;
}

#! A2A Artifact
public hashdecl A2aArtifact {
    #! Unique artifact identifier
    *string artifactId;

    #! Artifact name
    *string name;

    #! Artifact description
    *string description;

    #! Artifact parts
    list<hash<auto>> parts;

    #! Artifact metadata
    *hash<auto> metadata;

    #! Extension URIs (v1.0)
    *list<string> extensions;
}

#! A2A Push Notification Configuration
public hashdecl A2aPushNotificationConfig {
    #! Webhook URL for push notifications
    string url;

    #! Authentication for the webhook
    *hash<auto> authentication;

    #! Token for verification
    *string token;
}

#! A2A Text Part
public hashdecl A2aTextPart {
    #! Part type: "text"
    string type = "text";

    #! Text content
    string text;

    #! Part metadata
    *hash<auto> metadata;
}

#! A2A File Part
public hashdecl A2aFilePart {
    #! Part type: "file"
    string type = "file";

    #! File information
    hash<auto> file;

    #! Part metadata
    *hash<auto> metadata;
}

#! A2A Data Part
public hashdecl A2aDataPart {
    #! Part type: "data"
    string type = "data";

    #! Structured data
    auto data;

    #! Part metadata
    *hash<auto> metadata;
}

#! A2A Client class for connecting to A2A agents
/** Provides a client for the Agent-to-Agent (A2A) protocol, enabling agent-to-agent
    collaboration via JSON-RPC 2.0 over HTTP(S) with SSE streaming.

    Unlike MCP, A2A does not require an initialize() handshake. Instead, agents
    are discovered via their Agent Card at \c /.well-known/agent-card.json.

    @par Example:
    @code{.py}
    A2aClient client("http://localhost:8080");

    # Get agent card
    hash<auto> card = client.getAgentCard();

    # Send a message
    hash<auto> task = client.sendMessage({
        "role": "user",
        "parts": ({"type": "text", "text": "Hello!"},),
    });
    @endcode

    @since json 1.11
*/
#! Callback name that receives every streaming event regardless of kind
/** @see @ref A2aClient::A2aClient::setCallback()
*/
public const A2aAnyEventCallback = "*";

#! Convenience callback names accepted by @ref A2aClient::A2aClient::setCallback()
/** Maps each convenience name to the event type it selects.  The event types themselves are
    the v0.3 names; a v1.0 stream is normalized to them by
    @ref A2aClient::a2aTranslateSseEventToV03() before any callback runs, so a caller
    registers once and does not care which protocol version the peer speaks.
*/
public const A2aLegacyCallbackNames = {
    "onTaskStatusUpdate": "TaskStatusUpdateEvent",
    "onTaskArtifactUpdate": "TaskArtifactUpdateEvent",
    "onTaskMessageUpdate": "TaskMessageUpdateEvent",
};

public class A2aClient {

    private:internal {
        #! the proof that the code that created the client passed the caller check of a connection manager
        /** The constructor creates the first manager, and close() creates it again: the code that created the client
            decides, so a client that the host creates and lends to restricted code keeps working for it, only for the
            target that it had when it was created (the proof is bound to it) (qore#7262)
        */
        *HttpClientIo::HttpClientCreatorProof creator_proof;

        #! the TLS options of the connection managers of the client, from the TLS client options of its options
        /** Read when the client is created (the client certificate and key are loaded then) and given to every
            manager that the client creates, also the managers that close() creates again (qore#9124)
        */
        hash<auto> tls_mgr_opts = {};
        #! HTTP-level connection manager options forwarded from opts (qore#9749)
        hash<auto> http_mgr_opts = {};
        #! Proxy URL forwarded to every connection manager of the client (qore#9722)
        *string proxy_url;
    }
    public {
        #! Default connect timeout (30 seconds)
        const DefaultConnectTimeout = 30000;

        #! Default I/O timeout (60 seconds)
        const DefaultTimeout = 60000;

        #! The maximum size of a JSON document that answers a streaming call in place of an event stream
        const MaxStreamErrorSize = 1024 * 1024;

        #! The maximum length of the content type of a response in the text of an exception
        const MaxErrorContentTypeLength = 100;

        #! The maximum length of the interfaces of an agent card in the text of an exception
        const MaxInterfacesLength = 300;

        #! The JSON-RPC error code for a method that the server does not know
        const JsonRpcMethodNotFound = -32601;

        #! Default agent card path
        const AgentCardPath = "/.well-known/agent-card.json";

        #! HTTP status codes that say that a server has nothing at an address
        /** 501 is the answer of a \c %HttpServer without a handler for the address
        */
        const NoCardStatus = (404, 405, 501);

        #! JSON-RPC version
        const JsonRpcVersion = "2.0";
    }

    private {
        #! The server URL
        string url;

        #! The request path extracted from the URL
        string url_path;

        #! Async I/O connection manager for all HTTP requests (JSON-RPC and SSE streaming)
        HttpClientIo::HttpClientConnectionManager mgr;

        #! Held while the connection manager is replaced or limited
        Mutex mgr_lck();

        #! The limit of a copy that uses the connection manager of the original; 0 = none
        int body_size_limit = 0;

        #! Connect timeout in milliseconds
        int connect_timeout;

        #! Transfer timeout in milliseconds
        int timeout;

        #! JSON-RPC request ID counter
        int rpc_id = 0;

        #! Cached agent card
        *hash<auto> agent_card;

        #! Logger
        *LoggerInterface logger;

        #! Mutex for thread safety
        Mutex lck();

        #! The number of threads that are closing the client: streams end while it is not 0
        Counter closing();

        #! True for a copy that uses the connection manager of the original, which it does not close
        bool shared_mgr = False;

        #! SSE listener counter
        Counter sse_cnt();

        #! Callbacks for events
        hash<string, code<nothing(string, hash<auto>)>> callbacks;

        #! Detected/configured A2A protocol version
        string protocol_version = A2aVersionV03;

        #! The addresses in the agent card if it has interfaces, but none for the client; see getInterfaceVersion()
        *string other_interfaces;

        #! True if the agent card must be read before the first call to get the protocol version
        bool detect_version = False;

        #! Held while the agent card is read for the protocol version
        Mutex detect_lck();

        #! Extra headers for all requests (e.g., auth tokens)
        hash<auto> default_headers;

        #! Extension URIs requested on every call, sent in the \c A2A-Extensions service parameter
        list<string> requested_extensions();

        #! Extension URIs the agent activated on the last call
        list<string> activated_extensions();

        #! Protocol for the connection manager ("h1", "h2", "h3", or "auto")
        string protocol = "auto";
    }

    #! Creates the A2aClient with the given URL and options
    /** @param url the URL of the A2A agent; a login in it is sent with every request as HTTP basic authentication, also
            when \a opts has a \c username and \c password, unless the \c headers option has an \c Authorization
            field, in any case (since A2aClient 1.5 also with streaming calls)
        @param opts optional client options:
            - \c connect_timeout: connection timeout in milliseconds (default: 30000)
            - \c timeout: transfer timeout in milliseconds (default: 60000); a streaming call waits for the
              response for this time at most, and has no time limit once the server has answered; 0 means no limit
            - \c logger: a LoggerInterface object for logging
            - \c headers: extra default headers as a hash
            - \c detect_version: if @ref True "True", the first call reads the agent card first, if it has not been
              read, and uses the protocol version that the card has for the address of the client, or \c "0.3" for an
              agent that has no card at the addresses of the protocol, and for one whose card is not for this address;
              if the agent answers with an error, or with something else than a card, the call uses \c "0.3", its error
              names this answer, too, and the next call reads the card again; if not (the default), calls use the
              protocol version \c "0.3" until getAgentCard() or setProtocolVersion() is called (since A2aClient 1.9)
            - \c username and \c password: the login sent as HTTP basic authentication, unless the URL has a login or
              the headers have an \c Authorization field
            - \c proxy: the URL of an HTTP proxy, ex: \c "http://user:pass@proxy:8080"; all connections of the client
              are made through it, also those made after close(), and the login in the proxy URL is used for the
              proxy (see
              @ref HttpClientIo::HttpClientConnectionManagerOptions "HttpClientConnectionManagerOptions")
            - the TLS client options of @ref Qore::HTTPClient "HTTPClient" (@ref HttpClientIo::HttpClientTlsOptions
              "HttpClientTlsOptions": \c ssl_verify_cert, \c ssl_ca_file, \c ssl_ca_path, \c ssl_trust_store,
              \c ssl_pinned_cert, \c ssl_cert_path, \c ssl_cert_data, \c ssl_key_path, \c ssl_key_data,
              \c ssl_key_password and the others of the list): they apply to every connection of the client, also
              after close(); the client certificate and key are read when the client is created (see
              @ref ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions()
              "HttpConnection::getAsyncTlsManagerOptions()"; qore#9124)

        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value
    */
    constructor(string url, *hash<auto> opts) {
        # the TLS client options of the caller, checked (qore#9124)
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        if (exists opts.proxy && (opts.proxy.typeCode() != NT_STRING || opts.proxy.val())) {
            proxy_url = opts.proxy;
        }
        # the proof of the code that creates the client, or the one that the trusted creator of the connection that
        # creates it grants, bound to its target, proxy and CA locations (qore#7262, qore#9124, qore#9722)
        creator_proof = HttpClientIo::HttpClientCreatorProof::forClient(url, {
            "proxy": proxy_url,
            "ssl_ca_file": tls.ssl_ca_file,
            "ssl_ca_path": tls.ssl_ca_path,
        });
        # the client certificate and key are read now, by the code that creates the client (qore#9124)
        tls_mgr_opts = ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(tls);
        self.url = url;
        # the request target: the path and query of the URL, encoded, without any fragment, and always starting with
        # "/" (qore#9089)
        url_path = Util::get_http_request_target(url);
        connect_timeout = opts.connect_timeout ?? DefaultConnectTimeout;
        timeout = opts.timeout ?? DefaultTimeout;
        logger = opts.logger;
        default_headers = opts.headers ?? {};
        detect_version = opts.detect_version ? True : False;
        http_mgr_opts = HttpClientIo::http_client_http_manager_options(opts);
        if (*string auth = HttpClientIo::http_client_basic_auth_header(opts, default_headers, self.url)) {
            default_headers."Authorization" = auth;
        }

        if (opts.http_version == "1.0" || opts.http_version == "1.1") {
            protocol = "h1";
        } else if (http_mgr_opts.protocol) {
            protocol = http_mgr_opts.protocol;
        }
        mgr = createConnectionManager();
    }

    #! Destroys the client and cleans up resources
    destructor() {
        # read before the manager, as in close()
        bool shared = shared_mgr;
        *code<nothing()> closer;
        try {
            closer = mgr.getCloser();
        } catch (hash<ExceptionInfo> ex) {
            # a client that restricted code which does not own its connection manager deletes does not close the
            # manager's connections (qore#7828): the manager closes them when it is deleted
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
        closeIntern(shared ? NOTHING : closer);
    }

    #! Returns the server URL
    string getUrl() {
        return url;
    }

    #! Returns the detected or configured A2A protocol version
    /** @return \c "0.3" or \c "1.0"
    */
    string getProtocolVersion() {
        return protocol_version;
    }

    #! Sets the A2A protocol version to use
    /** Overrides auto-detection from the agent card.
        @param version the protocol version (\c "0.3" or \c "1.0")
    */
    setProtocolVersion(string version) {
        protocol_version = version;
        remove other_interfaces;
        detect_version = False;
    }

    #! Retrieves the agent card, trying v1.0 path first then falling back to v0.3
    /** Auto-detects protocol version from the agent card format.
        If the card has \c supportedInterfaces, protocol version is set to the one of the interface with the address of
        the client, or to \c "1.0" if there is none.

        @return the agent card information (always in v0.3 internal format)

        @throw A2A-HTTP-ERROR the agent answers with an HTTP status other than 2xx; the argument has \c status_code
        with that status, and \c no_card with @ref True if the agent has no card: both addresses of the card, the one
        of version 1.0 and the one of 0.3, were answered with 404, 405, or 501
        @throw A2A-AGENT-CARD-ERROR if the request fails without an answer or the response cannot be parsed; the
        argument has \c status_code with the HTTP status of the response, if there is one
    */
    hash<auto> getAgentCard() {
        return readAgentCard(A2aVersionV10);
    }

    #! Reads the agent card and sets the protocol version
    /** @param other_version the protocol version if the card has interfaces, but none with the address of the client

        See @ref getAgentCard() for the return value and the exceptions
    */
    private:internal hash<auto> readAgentCard(string other_version) {
        # the status of the response with the card
        *int status;
        try {
            # Try v1.0 path first
            string card_path = AgentCardPathV10;
            *string response_body;
            bool got_card = False;
            *int v10_status;

            hash<auto> req_headers = {
                "Accept": MimeTypeJson,
            } + default_headers;

            try {
                hash<auto> resp = mgr.request(url, "GET", card_path, req_headers, NOTHING, NOTHING, True,
                    getRequestOptions());
                v10_status = resp.status_code;
                if (resp.status_code >= 200 && resp.status_code < 300) {
                    status = resp.status_code;
                    response_body = resp.body;
                    got_card = True;
                }
            } catch () {
                # v1.0 path not available, fall through to v0.3
            }

            # Fall back to v0.3 path
            if (!got_card) {
                card_path = AgentCardPath;
                hash<auto> resp = mgr.request(url, "GET", card_path, req_headers, NOTHING, NOTHING, True,
                    getRequestOptions());
                if (resp.status_code < 200 || resp.status_code >= 300) {
                    throw "A2A-HTTP-ERROR", sprintf("Failed to get agent card: HTTP %d", resp.status_code), {
                        "status_code": resp.status_code,
                        "no_card": inlist(v10_status, NoCardStatus) && inlist(resp.status_code, NoCardStatus),
                    };
                }
                status = resp.status_code;
                response_body = resp.body;
            }

            hash<auto> card = parse_json(response_body, json_peer_parse_options());

            # Auto-detect protocol version from card structure
            if (card.supportedInterfaces) {
                *string version = getInterfaceVersion(card.supportedInterfaces);
                protocol_version = version ?? other_version;
                other_interfaces = version ? NOTHING : describeInterfaces(card.supportedInterfaces);
                # Translate v1.0 card to v0.3 internal format
                card = a2aTranslateAgentCardToV03(card);
            } else {
                protocol_version = A2aVersionV03;
                remove other_interfaces;
            }
            detect_version = False;

            lck.lock();
            on_exit lck.unlock();
            agent_card = card;
            return card;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "A2A-HTTP-ERROR") {
                rethrow;
            }
            throw "A2A-AGENT-CARD-ERROR", sprintf("Failed to get agent card: %s: %s", ex.err, ex.desc),
                (status ? {"status_code": status} : NOTHING);
        }
    }

    #! Returns the protocol version of the interface with the address of the client, if the agent card has one
    /** Each interface of a card has an address and a version of its own.  A server can have more than one name, so that
        an interface with the same path is enough, but one on the same server comes first.  A card is read from the root
        of the server: it belongs to a client that has this address, whatever the addresses of its interfaces are

        @param interfaces the interfaces in the card, the preferred one first

        @return the version, or @ref nothing if the card has no interface for the client
    */
    private:internal *string getInterfaceVersion(softlist<auto> interfaces) {
        *hash<string, string> own = getEndpoint(url);
        *string version;
        int best = 0;
        foreach auto i in (interfaces) {
            # the client uses JSON-RPC
            if (i.typeCode() != NT_HASH || (exists i.protocolBinding && i.protocolBinding != "JSONRPC")) {
                continue;
            }
            *hash<string, string> endpoint = getEndpoint(i.url);
            if (!own || !endpoint) {
                continue;
            }
            int match = endpoint.path == own.path
                ? (endpoint.server == own.server ? 3 : 2)
                : (own.path == "" ? 1 : 0);
            if (match > best) {
                best = match;
                version = i.protocolVersion.toString() =~ /^0(\.|$)/ ? A2aVersionV03 : A2aVersionV10;
            }
        }
        return version;
    }

    #! Returns the addresses and the versions of the interfaces in an agent card for an error message
    /** Of each address, the text has only the server and the path, without a user, a query, or a fragment
    */
    private:internal static string describeInterfaces(softlist<auto> interfaces) {
        list<string> l = map sprintf("%s (%s %s)", A2aClient::describeAddress($1.url), $1.protocolBinding ?? "JSONRPC",
            $1.protocolVersion ?? A2aVersionV10), interfaces, $1.typeCode() == NT_HASH;
        string rv = l.join(", ");
        return rv.length() > MaxInterfacesLength ? rv.substr(0, MaxInterfacesLength) + "..." : rv;
    }

    #! Returns the server and the path of an address for an error message
    private:internal static string describeAddress(auto address) {
        *hash<string, string> endpoint = getEndpoint(address);
        if (!endpoint) {
            return address.val() ? "an invalid address" : "no address";
        }
        string path = endpoint.path;
        path =~ s/[?#].*$//s;
        return endpoint.server + path;
    }

    #! Returns the server and the path of an address to compare them, or @ref nothing if it is no address
    private:internal static *hash<string, string> getEndpoint(auto address) {
        if (address.typeCode() != NT_STRING) {
            return;
        }
        try {
            hash<UrlInfo> info = parse_url(address);
            if (!info.host.val()) {
                return;
            }
            string path = info.path ?? "";
            path =~ s/\/+$//;
            return {
                "server": sprintf("%s:%d", info.host.lwr(), info.port ?? (info.protocol == "http" ? 80 : 443)),
                "path": path,
            };
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PARSE-URL-ERROR") {
                rethrow;
            }
        }
    }

    #! Reads the agent card if the client must use the protocol version of the agent and does not know it yet
    /** Concurrent first calls read the card once.  An agent can be used without a card: if it has none at the addresses
        of the protocol, its calls use version 0.3, and the card is not asked for again.  After any other answer without
        a card, such as a refused login, the call uses version 0.3, too, and the next call asks for the card again.  An
        error without an answer is raised

        @return the reason why the version of the agent is not known, if this is to be told if the call fails
    */
    private:internal *string detectProtocolVersion() {
        if (!detect_version) {
            return;
        }
        detect_lck.lock();
        on_exit detect_lck.unlock();
        # another thread can have read it while this one waited
        if (!detect_version) {
            return;
        }
        try {
            readAgentCard(A2aVersionV03);
        } catch (hash<ExceptionInfo> ex) {
            if (!ex.arg.status_code) {
                rethrow;
            }
            if (!ex.arg.no_card) {
                logDebug("the agent card cannot be read; using version %y", protocol_version);
                return ex.desc;
            }
            logDebug("the agent has no card at the addresses of the protocol; using version %y", protocol_version);
            detect_version = False;
        }
    }

    #! Makes a call with the protocol version of the agent
    /** If the call fails because of its version, or can have failed because of it, the error says how the version was
        found

        @param call makes the call

        @return the return value of the call
    */
    private:internal auto callWithVersion(code<auto ()> call) {
        *string reason = detectProtocolVersion();
        if (!reason && !other_interfaces) {
            return call();
        }
        try {
            return call();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err !~ /^A2A-/) {
                rethrow;
            }
            if (!reason) {
                # an agent that does not know the method of the call, or that has nothing at the address of the client,
                # can have another version at another address
                if (ex.arg.code !== JsonRpcMethodNotFound
                    && !(ex.err == "A2A-HTTP-ERROR" && inlist(ex.arg.status_code, NoCardStatus))) {
                    rethrow;
                }
                rethrow ex.err, sprintf("%s (version %s of the protocol was used, as the agent card has no JSON-RPC "
                    "interface with the address of this client; it has: %s)", ex.desc, protocol_version,
                    other_interfaces), ex.arg;
            }
            rethrow ex.err, sprintf("%s (version %s of the protocol was used, as the agent card could not be read: %s)",
                ex.desc, protocol_version, reason), ex.arg;
        }
    }

    #! Retrieves the authenticated extended agent card via JSON-RPC
    /** @return the extended agent card

        @throw A2A-ERROR if the JSON-RPC call fails
    */
    hash<auto> getAuthenticatedExtendedCard() {
        return doRpcCall("agent/getAuthenticatedExtendedCard");
    }

    #! Sends a message to the agent
    /** @param msg the message to send, must include \c role and \c parts; each part gives its type as \c kind, as in
        the protocol, or as \c type
        @param config optional configuration including \c contextId, \c metadata, etc.; the context ID is sent in the
        message, where the protocol has it

        @return the answer of the agent: the task resulting from the message with \c kind \c "task", or a message with
        \c kind \c "message" from an agent that answers without a task

        @throw A2A-ERROR if the JSON-RPC call fails
    */
    hash<auto> sendMessage(hash<auto> msg, *hash<auto> config) {
        # Ensure messageId is set — required by v1.0 and some v0.3 servers
        if (!msg.messageId) {
            msg.messageId = get_random_bytes(16).toHex();
        }
        hash<auto!> params = ({
            "message": msg,
        });
        if (config) {
            params += config;
        }
        hash<auto> rv = doRpcCall("message/send", params);
        # protocol version 1.0 has no "kind", and some agents leave it out
        return !rv || rv.kind ? rv : rv + {"kind": rv.status ? "task" : "message"};
    }

    #! Sends a message with SSE streaming for real-time updates
    /** @param msg the message to send
        @param on_event callback called for each SSE event; receives <tt>(string</tt> event_type, hash event_data)
        @param config optional configuration

        @throw A2A-ERROR if the request fails, the agent answers with a JSON-RPC error, also as a JSON document in place
        of the event stream, or the response has another content type than an event stream (since A2aClient 1.6)
        @throw A2A-HTTP-ERROR the response has an HTTP status other than 2xx, also for a redirect, which streaming calls
        do not follow (since A2aClient 1.6)

        @note the \c timeout option of the client limits the wait for the response of the server, which raises
        \c A2A-ERROR; an open stream has no time limit (since A2aClient 1.6)

        @note a response without a content type is read as an event stream: a JSON-RPC error without one gives no event
        and no error
    */
    sendMessageStream(hash<auto> msg, code<auto (string, hash<auto>)> on_event, *hash<auto> config) {
        # Ensure messageId is set
        if (!msg.messageId) {
            msg.messageId = get_random_bytes(16).toHex();
        }
        hash<auto!> params;
        params.message = msg;
        if (config) {
            params += config;
        }
        doRpcStream("message/stream", params, on_event);
    }

    #! Gets task information by ID
    /** @param id the task ID
        @param opts optional parameters (e.g., \c historyLength)

        @return the task information

        @throw A2A-ERROR if the task is not found or the call fails
    */
    hash<auto> getTask(string id, *hash<auto> opts) {
        hash<auto!> params = {"id": id};
        if (opts) {
            params += opts;
        }
        return doRpcCall("tasks/get", params);
    }

    #! Cancels a task
    /** @param id the task ID to cancel

        @return the updated task information

        @throw A2A-ERROR if the task cannot be canceled
    */
    hash<auto> cancelTask(string id) {
        return doRpcCall("tasks/cancel", {"id": id});
    }

    #! Lists tasks with optional filtering
    /** @param opts optional parameters for filtering/pagination (e.g., \c contextId, \c limit, \c offset)

        @return task list result

        @throw A2A-ERROR if the call fails
    */
    hash<auto> listTasks(*hash<auto> opts) {
        return doRpcCall("tasks/list", opts);
    }

    #! Resubscribes to SSE events for an existing task
    /** @param id the task ID
        @param on_event callback for SSE events

        @throw A2A-ERROR if the resubscription fails, the agent answers with a JSON-RPC error, also as a JSON document
        in place of the event stream, or the response has another content type than an event stream (since A2aClient
        1.6)
        @throw A2A-HTTP-ERROR the response has an HTTP status other than 2xx, also for a redirect, which streaming calls
        do not follow (since A2aClient 1.6)

        @note the \c timeout option of the client limits the wait for the response of the server, which raises
        \c A2A-ERROR; an open stream has no time limit (since A2aClient 1.6)

        @note a response without a content type is read as an event stream: a JSON-RPC error without one gives no event
        and no error
    */
    resubscribe(string id, code<auto (string, hash<auto>)> on_event) {
        doRpcStream("tasks/resubscribe", {"id": id}, on_event);
    }

    #! Sets push notification configuration for a task
    /** @param task_id the task ID
        @param config the push notification configuration

        @return the result of the operation with the task ID as \c id and the ID of the configuration as
        \c pushNotificationConfigId, if the agent gives one

        @throw A2A-ERROR if the call fails
    */
    hash<auto> setPushNotificationConfig(string task_id, hash<auto> config) {
        # the protocol has the task ID as "taskId" here, unlike in the other calls; the agents of the A2aServerHandler
        # module read "id"
        return getPushNotificationResult(task_id, doRpcCall("tasks/pushNotificationConfig/set", {
            "taskId": task_id,
            "id": task_id,
            "pushNotificationConfig": config,
        }));
    }

    #! Gets push notification configuration for a task
    /** @param task_id the task ID

        @return the push notification configuration as \c pushNotificationConfig with the task ID as \c id and the ID
        of the configuration as \c pushNotificationConfigId, if the agent gives one

        @throw A2A-ERROR if the call fails
    */
    hash<auto> getPushNotificationConfig(string task_id) {
        return getPushNotificationResult(task_id,
            doRpcCall("tasks/pushNotificationConfig/get", {"id": task_id}));
    }

    #! Lists push notification configurations for a task
    /** @param task_id the task ID

        @return a hash with the task ID as \c id and the list of push notification configurations as
        \c pushNotificationConfigs

        @throw A2A-ERROR if the call fails
    */
    hash<auto> listPushNotificationConfigs(string task_id) {
        return getPushNotificationResult(task_id,
            doRpcCall("tasks/pushNotificationConfig/list", {"id": task_id}));
    }

    #! Deletes push notification configuration for a task
    /** @param task_id the task ID
        @param push_id the push notification config ID to delete

        @return the result of the operation with the task ID as \c id

        @throw A2A-ERROR if the call fails
    */
    hash<auto> deletePushNotificationConfig(string task_id, string push_id) {
        return getPushNotificationResult(task_id, doRpcCall("tasks/pushNotificationConfig/delete", {
            "id": task_id,
            "pushNotificationConfigId": push_id,
        }));
    }

    #! Returns the result of a call for push notification configurations with the same keys for every agent
    /** An agent answers as the protocol says, ex: with \c taskId and \c null for a deleted configuration, or as the
        agents of the A2aServerHandler module do, with \c id and \c pushNotificationConfigId
    */
    private:internal static hash<auto> getPushNotificationResult(string task_id, hash<auto> result) {
        hash<auto> rv = {"id": task_id} + result;
        if (!rv.pushNotificationConfigId && rv.pushNotificationConfig.id) {
            rv.pushNotificationConfigId = rv.pushNotificationConfig.id;
        }
        return rv;
    }

    #! Sets a callback fired for each event received on a streaming call
    /** Registered callbacks are dispatched by @ref sendMessageStream() and
        @ref resubscribe() alongside the per-call \c on_event handler, so a caller can
        register a handler once instead of passing one to every streaming call.

        The callback name is the event type: \c "TaskStatusUpdateEvent",
        \c "TaskArtifactUpdateEvent" or \c "TaskMessageUpdateEvent", or one of the
        @ref A2aLegacyCallbackNames "convenience aliases" (\c "onTaskStatusUpdate", …).
        Register under @ref A2aAnyEventCallback to receive every event.

        A v1.0 stream is normalized to the v0.3 event names before dispatch, so the same
        registration works against a peer speaking either protocol version.

        @param name the event type, a convenience alias, or @ref A2aAnyEventCallback
        @param cb called with the event kind and the event data

        @note a callback that throws is logged and does not abort the stream: one bad handler
        must not tear down a subscription the caller is relying on

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed, and its sandbox did not create this client: the
        callback is called for the streams of every user of the client

        @par Example:
        @code{.py}
client.setCallback("onTaskStatusUpdate", sub (string kind, hash<auto> data) {
    printf("task %y is now %y\n", data.params.id, data.params.status.state);
});
client.sendMessageStream(msg, sub (string kind, hash<auto> data) {});
        @endcode

        @see @ref removeCallback()
    */
    setCallback(string name, code<nothing(string, hash<auto>)> cb) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the callbacks of");
        setCallbackIntern(name, cb);
    }

    #! Returns code that registers callbacks as @ref setCallback() does, without the check of its caller
    /** For an object that registers callbacks of its own later, also when it is lent: the code that creates the object
        needs the right to change the client, not the code that starts it.

        @return code to call with the arguments of @ref setCallback(); the caller must not give it to other code

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed, and its sandbox did not create this client

        @since %A2aClient 1.8
    */
    code<nothing(string, code<nothing(string, hash<auto>)>)> getCallbackSetter() {
        SandboxManager::checkObjectOwnedByCaller(self, "change the callbacks of");
        return \setCallbackIntern();
    }

    #! Registers a callback; the right to do it has been checked
    private:internal nothing setCallbackIntern(string name, code<nothing(string, hash<auto>)> cb) {
        lck.lock();
        on_exit lck.unlock();
        callbacks{name} = cb;
    }

    #! Removes a callback
    /** @param name the callback name to remove
    */
    removeCallback(string name) {
        lck.lock();
        on_exit lck.unlock();
        remove callbacks{name};
    }

    #! Requests the given protocol extensions on every subsequent call
    /** The URIs are sent in the \c A2A-Extensions service parameter; the agent activates the subset it
        supports and echoes it back, which @ref getActivatedExtensions() reports.

        @param uris the extension URIs to request; pass an empty list to stop requesting extensions

        @note An agent that does not support a requested extension ignores it, so requesting an extension is
        always safe; use @ref checkRequiredExtensions() to verify that everything the agent marks as
        \c required has been requested.

        @since A2aClient 1.0
    */
    requestExtensions(softlist<string> uris) {
        lck.lock();
        on_exit lck.unlock();
        requested_extensions = (map trim($1), uris, trim($1).val()) ?? ();
    }

    #! Returns the extension URIs requested on every call
    /** @since A2aClient 1.0
    */
    list<string> getRequestedExtensions() {
        lck.lock();
        on_exit lck.unlock();
        return requested_extensions;
    }

    #! Returns the extension URIs the agent activated on the last call
    /** An agent reports the extensions it actually applied by echoing the \c A2A-Extensions service parameter
        in its response; an agent that activates none, or that does not implement extensions at all, yields an
        empty list.

        @return the activated extension URIs

        @since A2aClient 1.0
    */
    list<string> getActivatedExtensions() {
        lck.lock();
        on_exit lck.unlock();
        return activated_extensions;
    }

    #! Verifies that every extension the agent marks as required has been requested
    /** @param card the agent card to check against; the cached agent card is used if not given

        @return the required extension URIs that have not been requested; an empty list if all requirements
        are met

        @note The agent card must have been fetched, or supplied here, for this check to be meaningful; with
        no card at all every check trivially passes.

        @since A2aClient 1.0
    */
    list<string> checkRequiredExtensions(*hash<auto> card) {
        list<string> required = a2aGetRequiredCardExtensions(card ?? getCachedAgentCard());
        hash<string, bool> requested = (map {$1: True}, getRequestedExtensions()) ?? {};
        return (map $1, required, !requested{$1}) ?? ();
    }

    #! Returns the cached agent card, if any
    *hash<auto> getCachedAgentCard() {
        lck.lock();
        on_exit lck.unlock();
        return agent_card;
    }

    #! Limits the maximum size of a response body for all requests of the client
    /** A maximum size given in the options of the client that is higher than the limit, or that is \c 0 (no limit), is
        lowered to it; a response body that exceeds it raises an exception.  The limit can only be lowered, and applies
        until the client is destroyed, also after @ref close(): a higher limit than the current one has no effect.  Any
        code that has the client can lower the limit, for all users of the client.

        The limit is also that of an event of an event stream.  A copy has the limit that the original has when it is
        made; a limit that is set for the copy then does not apply to the original.

        @param limit the limit in bytes, which must be positive

        @par Example
        @code{.py}
client.limitMaxResponseBodySize(10 * 1024 * 1024);
        @endcode

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseBodySizeLimit()

        @since A2aClient 1.13
    */
    limitMaxResponseBodySize(int limit) {
        # pinned: the client can be deleted while the call waits
        Mutex lck_pin = mgr_lck;
        AutoLock al(lck_pin);
        if (shared_mgr) {
            # the original keeps its limit
            body_size_limit = HttpClientIo::http_client_lower_body_size_limit(limit, body_size_limit);
        } else {
            mgr.limitMaxResponseBodySize(limit);
        }
    }

    #! Returns the highest maximum size of a response body that the client uses; 0 means any
    /** @return the limit set with @ref limitMaxResponseBodySize(); 0 if there is none

        @since A2aClient 1.13
    */
    int getMaxResponseBodySizeLimit() {
        int mgr_limit = mgr.getMaxResponseBodySizeLimit();
        return body_size_limit
            ? HttpClientIo::http_client_limit_body_size(mgr_limit, body_size_limit)
            : mgr_limit;
    }

    #! Returns the options of a request; nothing if the limit of the connection manager is enough
    private:internal *hash<HttpClientIo::HttpClientRequestOptions> getRequestOptions() {
        if (body_size_limit) {
            return <HttpClientIo::HttpClientRequestOptions>{
                "max_response_body_size": HttpClientIo::http_client_limit_body_size(mgr.getMaxResponseBodySize(),
                    body_size_limit),
            };
        }
    }

    #! The copy uses the connections of the original until it is closed itself
    /** Closing or deleting the copy does not affect the original and its streams.  The shared connections end with the
        original, and the requests of the copy fail then until it is closed itself.  Sandboxed code that copies a client
        that it is lent cannot close the copy

        @since A2aClient 1.4
    */
    copy() {
        # the copy uses the original's connections and must not close them
        shared_mgr = True;
        lck = new Mutex();
        detect_lck = new Mutex();
        mgr_lck = new Mutex();
        closing = new Counter();
        sse_cnt = new Counter();
    }

    #! Closes the client and releases resources
    /** The client can be used again after this call; a new connection is made for the next request

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the client's connection
        manager, such as code that the client is lent to, or may not make a new one; the client is not changed then
    */
    close() {
        # first, so that a refusal changes nothing: the session is that of the code that owns the client (qore#9899)
        # the closure does not keep the manager, which the close() of another thread can replace meanwhile
        # read before the manager: once it is False, the manager is the client's own
        bool shared = shared_mgr;
        HttpClientIo::HttpClientConnectionManager current = mgr;
        code<nothing()> closer = current.getCloser();
        closeIntern(shared ? NOTHING : closer, createConnectionManager());
    }

    #! Ends the session, closes the connections, and makes the client ready to be used again
    /** @param closer closes the connections of the manager; nothing if the calling code may not close them, or if they
        are those of the original of a copy
        @param new_mgr the manager for the next requests; nothing if the client is destroyed
    */
    private:internal closeIntern(*code<nothing()> closer, *HttpClientIo::HttpClientConnectionManager new_mgr) {
        closing.inc();
        # a close() that ends with an exception does not stop later streams, nor resume those that another one stops
        on_exit closing.dec();
        # Wait for any active SSE streams to finish
        sse_cnt.waitForZero();
        lck.lock();
        on_exit lck.unlock();
        if (new_mgr) {
            useConnectionManager(new_mgr);
        }
        remove agent_card;
        remove callbacks;
        if (closer) {
            closer();
        }
    }

    #! Returns the headers carrying the requested extensions, if any
    /** @return a hash with the \c A2A-Extensions service parameter, or an empty hash if no extensions are
        requested so that the header is omitted entirely

        @since A2aClient 1.0
    */
    private hash<auto> getExtensionRequestHeaders() {
        *string value = a2aMakeExtensionsHeader(getRequestedExtensions());
        return value ? {A2aExtensionsHeader: value} : {};
    }

    #! Records the extensions the agent activated from a response's headers
    /** @param resp_headers the response headers; header names are matched case-insensitively as required for
        HTTP

        @since A2aClient 1.0
    */
    private setActivatedExtensions(*hash<auto> resp_headers) {
        *string value;
        foreach string key in (keys resp_headers) {
            if (key.lwr() == A2aExtensionsHeader.lwr()) {
                value = resp_headers{key};
                break;
            }
        }
        list<string> active = a2aParseExtensionsHeader(value);
        lck.lock();
        on_exit lck.unlock();
        activated_extensions = active;
    }

    #! Performs a JSON-RPC call and returns the result
    /** @param method the JSON-RPC method name (v0.3 format, e.g., \c "message/send")
        @param params optional parameters

        @return the result from the JSON-RPC response (always in v0.3 internal format)

        @throw A2A-ERROR if the JSON-RPC response contains an error
        @throw A2A-HTTP-ERROR if the HTTP request fails
    */
    private hash<auto> doRpcCall(string method, *hash<auto> params) {
        return callWithVersion(auto sub () { return doRpcCallIntern(method, params); });
    }

    #! Performs a JSON-RPC call with the protocol version of the client; see @ref doRpcCall()
    private:internal hash<auto> doRpcCallIntern(string method, *hash<auto> params) {
        int id;
        {
            lck.lock();
            on_exit lck.unlock();
            id = ++rpc_id;
        }

        # Translate method name and params for v1.0 servers
        string wire_method = method;
        hash<auto> wire_headers;
        if (protocol_version == A2aVersionV10) {
            wire_method = a2aTranslateMethodToV10(method);
            wire_headers{A2aVersionHeader} = A2aVersionV10;
            # Translate SendMessage params to v1.0 format
            if (method == "message/send" && params) {
                params = a2aTranslateSendMessageParamsToV10(params);
            }
        } else if (method == "message/send" && params) {
            params = a2aCompleteSendMessageParamsV03(params);
        }

        hash<auto> request = {
            "jsonrpc": JsonRpcVersion,
            "method": wire_method,
            "id": id,
        };
        if (params) {
            request.params = params;
        }

        string body = make_json(request);
        logDebug("A2A RPC request: method=%y wire_method=%y id=%d version=%y",
            method, wire_method, id, protocol_version);

        try {
            hash<auto> req_headers = {
                "Content-Type": MimeTypeJson,
                "Accept": MimeTypeJson,
            } + default_headers + wire_headers + getExtensionRequestHeaders();
            hash<auto> resp = mgr.request(url, "POST", url_path, req_headers, body, timeout, True,
                getRequestOptions());

            # record the extensions the agent activated, whether or not the call itself succeeded
            setActivatedExtensions(resp.headers ?? resp."response-headers" ?? resp);

            if (resp.status_code < 200 || resp.status_code >= 300) {
                throw "A2A-HTTP-ERROR", sprintf("HTTP %d calling %y",
                    resp.status_code, method), {"status_code": resp.status_code};
            }

            hash<auto> result = parse_json(resp.body, json_peer_parse_options());

            checkRpcError(result);

            # the protocol has a list as the result of this call only: the configurations, each with its task
            if (method == "tasks/pushNotificationConfig/list" && result.result.typeCode() == NT_LIST) {
                list<auto> configs = result.result;
                return {"pushNotificationConfigs": (map $1.pushNotificationConfig ?? $1, configs)};
            }

            hash<auto> rv = result.result ?? {};

            # Translate v1.0 response back to v0.3 internal format
            if (protocol_version == A2aVersionV10 && rv) {
                # v1.0 SendMessageResponse can be either Task or Message (oneof), each in a wrapper: "task" or "message"
                # some agents answer without the wrapper: Task has "status" field; Message has "role" field
                if (rv.status) {
                    # Task response — translate states/roles/parts
                    rv = a2aTranslateTaskToV03(rv);
                } else if (rv.task) {
                    # Task response wrapped: {"task": {...}} — unwrap and translate
                    rv = a2aTranslateTaskToV03(rv.task);
                } else if (rv.message) {
                    # Message response wrapped: {"message": {...}} — unwrap and translate
                    rv = a2aTranslateMessageToV03(rv.message);
                } else if (rv.role) {
                    # Bare Message response — translate directly
                    rv = a2aTranslateMessageToV03(rv);
                }
                # Agent card responses (have "supportedInterfaces" field)
                if (rv.supportedInterfaces) {
                    rv = a2aTranslateAgentCardToV03(rv);
                }
                # List responses (have "tasks" field)
                if (rv.tasks) {
                    rv.tasks = map a2aTranslateTaskToV03($1), rv.tasks;
                }
            }

            return rv;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "A2A-ERROR" || ex.err == "A2A-HTTP-ERROR") {
                rethrow;
            }
            throw "A2A-ERROR", sprintf("Error calling A2A method %y: %s: %s", method, ex.err, ex.desc);
        }
    }

    #! Raises the error of a JSON-RPC response, if it has one
    private:internal static checkRpcError(auto response) {
        if (response.error) {
            throw "A2A-ERROR", sprintf("A2A error %d: %s", response.error.code, response.error.message),
                response.error;
        }
    }

    #! Raises an exception if the successful response of a streaming call is not an event stream
    /** An agent can answer with a JSON-RPC error as a JSON document in place of the event stream.  A response without a
        content type is taken as an event stream
    */
    private:internal checkStreamResponse(string method, int status, HttpClientIo::HttpClientStreamHandle stream,
            HttpClientStreamingIo::SseStreamReader reader) {
        string content_type = (stream.getResponse().headers."content-type" ?? "").toString();
        string media_type = trim(content_type.split(";")[0] ?? "").lwr();
        if (!media_type.val() || media_type == MimeTypeSse) {
            return;
        }
        if (media_type == MimeTypeJson || media_type.endsWith("+json")) {
            *binary body = reader.readBody(MaxStreamErrorSize, timeout > 0 ? timeout : DefaultTimeout);
            auto response;
            try {
                response = parse_json((body ?? binary()).toString("UTF-8"), json_peer_parse_options());
            } catch (hash<ExceptionInfo> ex) {
                # a body that is not valid UTF-8 (parse_json() raises INVALID-ENCODING) or not valid JSON
                # (JSON-PARSE-ERROR) is reported below, without the text of the document; any other error (for
                # example a thread interruption) is unexpected here and is rethrown
                if (ex.err != "INVALID-ENCODING" && ex.err != "JSON-PARSE-ERROR") {
                    rethrow;
                }
            }
            if (response.typeCode() == NT_HASH && response.error.typeCode() == NT_HASH) {
                checkRpcError(response);
            }
        }
        throw "A2A-ERROR", sprintf("HTTP %d calling %y: the response has content type %y instead of %y", status, method,
            media_type.length() > MaxErrorContentTypeLength
                ? media_type.substr(0, MaxErrorContentTypeLength) + "..."
                : media_type, MimeTypeSse);
    }

    #! Performs a JSON-RPC call with SSE streaming response
    /** Uses HttpClientIo and SseStreamReader for incremental SSE event reading
        across HTTP/1.x, HTTP/2, and HTTP/3.

        @param method the JSON-RPC method name
        @param params the request parameters
        @param on_event callback for each SSE event; receives (event_type, event_data)
    */
    private doRpcStream(string method, hash<auto> params, code<auto (string, hash<auto>)> on_event) {
        callWithVersion(auto sub () { doRpcStreamIntern(method, params, on_event); });
    }

    #! Performs a streaming call with the protocol version of the client; see @ref doRpcStream()
    private:internal doRpcStreamIntern(string method, hash<auto> params,
            code<auto (string, hash<auto>)> on_event) {
        int id;
        {
            lck.lock();
            on_exit lck.unlock();
            id = ++rpc_id;
        }

        # Translate method name and params for v1.0 servers
        string wire_method = method;
        hash<auto> extra_headers;
        if (protocol_version == A2aVersionV10) {
            wire_method = a2aTranslateMethodToV10(method);
            extra_headers{A2aVersionHeader} = A2aVersionV10;
            if (method == "message/stream" && params) {
                params = a2aTranslateSendMessageParamsToV10(params);
            }
        } else if (method == "message/stream" && params) {
            params = a2aCompleteSendMessageParamsV03(params);
        }

        hash<auto> request = {
            "jsonrpc": JsonRpcVersion,
            "method": wire_method,
            "id": id,
            "params": params,
        };

        string body = make_json(request);
        logDebug("A2A RPC stream request: method=%y wire_method=%y id=%d version=%y",
            method, wire_method, id, protocol_version);

        sse_cnt.inc();
        on_exit sse_cnt.dec();

        # the login of the URL, if any, which mgr.request() adds to the other calls (qore#9841)
        hash<auto> stream_headers = HttpClientIo::HttpClientConnectionManager::addUrlLogin(url, {
            "Accept": MimeTypeSse,
            "Content-Type": MimeTypeJson,
        } + default_headers + extra_headers);
        # the time limit of the response, not of the stream (qore#9841)
        int deadline = clock_get_monotonic_us() + timeout * 1000;
        HttpClientIo::HttpClientStreamHandle stream;
        try {
            stream = mgr.acquireAndStartStreaming(url, "POST", url_path, stream_headers, False, body,
                timeout > 0 ? deadline : NOTHING);
        } catch (hash<ExceptionInfo> ex) {
            # a thread cancellation or program interrupt must reach the caller, not be masked (qore#9841)
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            if (ex.err != "HTTPCLIENT-TIMEOUT") {
                rethrow;
            }
            # as a response that does not arrive in time
            throw "A2A-ERROR", sprintf("Stream request failed for %y: %s: %s", method, ex.err, ex.desc);
        }
        on_exit {
            # Ensure the streaming connection is properly closed so it's not
            # returned to the connection pool with unread SSE data
            try {
                stream.cancel();
            } catch () {}
        }
        try {
            HttpClientStreamingIo::SseStreamReader reader(stream, NOTHING, NOTHING,
                HttpClientIo::http_client_limit_body_size(HttpClientStreamingIo::DefaultMaxEventSize,
                    getMaxResponseBodySizeLimit()));

            # an error response has no events: it is not a stream that ended (qore#9770)
            *int status;
            while (!closing.getCount() && !exists status && !reader.isDone()) {
                int remaining = DefaultTimeout;
                if (timeout > 0) {
                    # rounded up, so that the wait does not end before the deadline
                    remaining = (deadline - clock_get_monotonic_us() + 999) / 1000;
                    if (remaining <= 0) {
                        throw "HTTPCLIENT-TIMEOUT", sprintf("request timed out after %d ms", timeout);
                    }
                }
                status = reader.waitForResponse(remaining);
            }
            if (exists status && (status < 200 || status >= 300)) {
                throw "A2A-HTTP-ERROR", sprintf("HTTP %d calling %y", status, method), {"status_code": status};
            }
            if (exists status) {
                checkStreamResponse(method, status, stream, reader);
            }

            while (!closing.getCount()) {
                *hash<SseMessageInfo> evt = reader.readEvent(timeout > 0 ? timeout : DefaultTimeout);
                if (!evt) {
                    if (reader.isDone()) {
                        break;
                    }
                    # Timeout — continue if not stopped
                    continue;
                }
                if (!evt.data.val()) {
                    continue;
                }
                try {
                    hash<auto> data = parse_json(evt.data, json_peer_parse_options());
                    string event_type = evt.event ?? "message";

                    if (protocol_version == A2aVersionV10) {
                        hash<auto> translated = a2aTranslateSseEventToV03(data);
                        event_type = translated.event_type;
                        data = translated.data;
                    }

                    on_event(event_type, data);
                    dispatchCallbacks(event_type, data);
                } catch (hash<ExceptionInfo> ex) {
                    logDebug("Error parsing SSE event: %s", log_get_masked_exception_summary(ex));
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # a thread cancellation or program interrupt must reach the caller, not be masked (qore#9841)
            if (ex.err == "SOCKET-CONNECT-ERROR" || ex.err == "SOCKET-ERROR"
                    || ex.err == "SOCKET-CLOSED" || ex.err == "HTTPCLIENT-STREAM-CLOSED"
                    || ex.err == "A2A-HTTP-ERROR" || ex.err == "A2A-ERROR"
                    || ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            throw "A2A-ERROR", sprintf("Stream request failed for %y: %s: %s", method, ex.err, ex.desc);
        }
    }

    #! Dispatches a streaming event to every callback registered for it
    /** Called for each event on a streaming call, after the per-call handler.  A snapshot is
        taken under the lock and the callbacks run outside it, so a handler may register or
        remove callbacks without deadlocking.

        @param event_type the event kind as it appears on the wire
        @param data the event data
    */
    private dispatchCallbacks(string event_type, hash<auto> data) {
        list<code<nothing(string, hash<auto>)>> cbs;
        {
            lck.lock();
            on_exit lck.unlock();
            if (!callbacks) {
                return;
            }
            foreach string name in (keys callbacks) {
                if (name == event_type || name == A2aAnyEventCallback
                        || A2aLegacyCallbackNames{name} == event_type) {
                    cbs += callbacks{name};
                }
            }
        }
        foreach code<nothing(string, hash<auto>)> cb in (cbs) {
            try {
                cb(event_type, data);
            } catch (hash<ExceptionInfo> ex) {
                # one bad handler must not tear down a subscription the caller relies on
                logDebug("A2A event callback for %y threw: %s", event_type, log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Uses a new connection manager, with the limit that the client has (see limitMaxResponseBodySize())
    /** @param new_mgr the connection manager; it is made before the call, as that can be refused
    */
    private:internal useConnectionManager(HttpClientIo::HttpClientConnectionManager new_mgr) {
        # a limit that is set at the same time is not lost
        Mutex lck_pin = mgr_lck;
        AutoLock al(lck_pin);
        if (*int limit = getMaxResponseBodySizeLimit()) {
            new_mgr.limitMaxResponseBodySize(limit);
        }
        mgr = new_mgr;
        shared_mgr = False;
    }

    #! Creates a new connection manager with current settings
    private HttpClientIo::HttpClientConnectionManager createConnectionManager() {
        # the proof of the code that created the client decides, also for the managers that close() creates again
        # (qore#7262)
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
                "connect_timeout": connect_timeout,
                "request_timeout": timeout,
                "protocol": protocol,
            };
        # the caller's TLS client options, for every manager of the client (qore#9124)
        mgr_opts += tls_mgr_opts;
        # HTTP-level connection manager options (qore#9749)
        mgr_opts += http_mgr_opts;
        if (proxy_url.val()) {
            mgr_opts.proxy_url = proxy_url;
        }
        return creator_proof
            ? new HttpClientIo::HttpClientConnectionManager(mgr_opts, creator_proof)
            : new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }

    #! Logs a debug message
    private logDebug(string fmt, ...) {
        if (logger) {
            logger.debug("%s", vsprintf(fmt, argv));
        }
    }
}

} # namespace A2aClient
