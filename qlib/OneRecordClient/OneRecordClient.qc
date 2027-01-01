# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file OneRecordClient.qc @brief ONE Record REST client implementation

/*  OneRecordClient.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %OneRecordClient namespace holds all public definitions in the %OneRecordClient module
public namespace OneRecordClient {

#! ONE Record REST client for interacting with ONE Record servers
/** Provides a client for the IATA ONE Record API (v2.2.0), enabling air cargo
    data sharing via REST APIs with JSON-LD payloads.

    @par Example:
    @code{.py}
    OneRecordClient client("https://1r.example.com");

    # Get server info
    hash<auto> info = client.getServerInfo();

    # Create a logistics object
    hash<auto> piece = client.createLogisticsObject({
        "\\@type": "cargo:Piece",
        "cargo:grossWeight": {"\\@type": "cargo:Value", "cargo:numericalValue": 25.0},
    });

    # Submit a change request
    string cr_uri = client.submitChangeRequest(piece.id, (
        <OneRecordOperation>{
            "op": "ADD",
            "s": piece.id,
            "p": CARGO_NS + "goodsDescription",
            "o": (<OneRecordOperationObject>{
                "hasDatatype": XSD_NS + "string",
                "hasValue": "Electronics",
            },),
        },
    ), 1);
    @endcode

    @since json 1.12
*/
public class OneRecordClient inherits HttpClientIo::AbstractOwnedObjects {
    public {
        #! Default connect timeout (30 seconds)
        const DefaultConnectTimeout = 30000;

        #! Default I/O timeout (60 seconds)
        const DefaultTimeout = 60000;
    }

    private {
        #! The server URL
        string url;

        #! The base path extracted from the URL
        string url_path;

        #! Async I/O connection manager for all HTTP requests
        HttpClientIo::HttpClientConnectionManager mgr;

        #! Connect timeout in milliseconds
        int connect_timeout;

        #! Transfer timeout in milliseconds
        int timeout;

        #! Logger
        *LoggerInterface logger;

        #! Mutex for thread safety
        Mutex lck();

        #! OAuth 2.0 token endpoint
        *string token_endpoint;

        #! OAuth 2.0 client ID
        *string client_id;

        #! OAuth 2.0 client secret
        *string client_secret;

        #! Current bearer token
        *string bearer_token;

        #! Token expiry time
        *date token_expiry;

        #! Default HTTP headers (including optional Basic auth) (qore#9749)
        hash<auto> default_headers = {};
    }

    private:internal {
        #! The connection manager of the requests to another origin, created at the first one (qore#9130)
        *HttpClientIo::HttpClientConnectionManager other_mgr;

        #! Protects \c other_mgr
        Mutex other_lck();

        #! If the requests go through a proxy on another host
        bool remote_proxy = False;
    }

    #! Creates the OneRecordClient with the given URL and options
    /** @param url the URL of the ONE Record server
        @param opts optional client options; the TLS client options (the \c ssl_* members and \c accept_all_certs
        of @ref OneRecordClient::OneRecordClientOptions "OneRecordClientOptions") apply to the origin of
        \a url: a request to another origin (an OAuth 2.0 token endpoint, a notification endpoint, or a redirect)
        verifies its server with the trust options only, without the verification opt-out, the pinned certificate
        and the client certificate; the client certificate and key are read when the client is created (qore#9130)

        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value

        @since json 1.12
        @note The client creates its @ref HttpClientIo::HttpClientConnectionManager "connection manager" when it is
        constructed, so the code that constructs it must be allowed to create one: code restricted from the \c NETWORK
        functional domain is refused.  The client is caller-scoped: it has no @ref
        HttpClientIo::HttpClientCreatorProof "creator proof" (qore#7262, qore#7295), so trusted code that lends it to
        restricted code lends the connections of its manager to any target, as it created them.  To lend a client of a
        fixed target to restricted code, lend a connection object of the ConnectionProvider module, or a RestClientIo (that
        is not given a shared connection manager), WebSocketClient, JsonRpcClientIo, YamlRpcClientIo, McpClient or A2aClient client, whose managers stay bound to
        the target of the client for the borrower
        @note A client with TLS options that apply to the origin of its URL only (a verification opt-out, a pinned
        certificate or a client certificate) makes its requests to another origin (an OAuth 2.0 token endpoint, a
        notification endpoint) with a copy of its connection manager, which it makes at the first such request.  The
        copy belongs to the code that created the client, whoever makes that request (see
        @ref HttpClientIo::AbstractOwnedObjects "AbstractOwnedObjects"): code that the client is lent to can
        make token and notification requests to another origin also before the owner did, also if it is restricted
        from the \c NETWORK functional domain, and the copy goes on after that code was stopped.  The network policy
        of the code that makes a request applies to its connection (qore#9899)
    */
    constructor(string url, *hash<OneRecordClientOptions> opts) {
        self.url = url;
        url_path = parse_url(url).path ?? "";
        connect_timeout = opts.connect_timeout ?? DefaultConnectTimeout;
        timeout = opts.timeout ?? DefaultTimeout;
        logger = opts.logger;
        token_endpoint = opts.tokenEndpoint;
        client_id = opts.clientId;
        client_secret = opts.clientSecret;
        bearer_token = opts.bearerToken;

        # the TLS client and HTTP options of the caller, checked; the client certificate and key are read now (qore#9130, qore#9749)
        hash<auto> http_mgr_opts = HttpClientIo::http_client_http_manager_options(opts);
        if (opts.headers.typeCode() == NT_HASH) {
            default_headers += opts.headers;
        }
        if (*string auth = HttpClientIo::http_client_basic_auth_header(opts, default_headers, self.url)) {
            default_headers."Authorization" = auth;
        }
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts =
            cast<hash<HttpClientIo::HttpClientConnectionManagerOptions>>({
                "connect_timeout": connect_timeout,
                "request_timeout": timeout,
            } + ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(opts) + http_mgr_opts);
        if (opts.proxy.val()) {
            mgr_opts.proxy_url = opts.proxy;
            remote_proxy = HttpUtil::HttpRedirectFollower::isRemoteProxy(opts.proxy);
        }
        mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }

    #! A client cannot be copied: its connections belong to it alone (qore#10009)
    /** To get another client with connections of its own, create one with the same arguments

        @throw COPY-ERROR always

        @since OneRecordClient 1.9
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied, as its connections belong to it alone: create another one",
            self.className());
    }

    #! Destroys the client
    destructor() {
        try {
            close();
        } catch (hash<ExceptionInfo> ex) {
            # a client that restricted code which does not own its connection manager deletes does not close the
            # manager's connections (qore#7828): the manager closes them when it is deleted
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
    }

    #! Returns the server URL
    string getUrl() {
        return url;
    }

    #! Limits the maximum size of a response body for all requests of the client
    /** A maximum size given in the options of the client that is higher than the limit, or that is \c 0 (no limit), is
        lowered to it; a response body that exceeds it raises an exception.  The limit can only be lowered, and applies
        until the client is destroyed, also after @ref close(): a higher limit than the current one has no effect.  Any
        code that has the client can lower the limit, for all users of the client.

        The limit applies also to the requests that the client makes to another origin.

        @param limit the limit in bytes, which must be positive

        @par Example
        @code{.py}
client.limitMaxResponseBodySize(10 * 1024 * 1024);
        @endcode

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseBodySizeLimit()

        @since OneRecordClient 1.12
    */
    limitMaxResponseBodySize(int limit) {
        # pinned: the client can be deleted while the call waits
        Mutex lck_pin = other_lck;
        AutoLock al(lck_pin);
        mgr.limitMaxResponseBodySize(limit);
        # a manager that is made later gets the limit of the client's manager
        if (other_mgr) {
            other_mgr.limitMaxResponseBodySize(limit);
        }
    }

    #! Returns the highest maximum size of a response body that the client uses; 0 means any
    /** @return the limit set with @ref limitMaxResponseBodySize(); 0 if there is none

        @since OneRecordClient 1.12
    */
    int getMaxResponseBodySizeLimit() {
        return mgr.getMaxResponseBodySizeLimit();
    }

    #! Closes the client connection
    /** Closes the connections of the client's connection manager and of the manager of its requests to another
        origin; both are closed also when closing the first one raises an exception, and the first exception is then
        raised

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the client's connection
        managers (see
        @ref HttpClientIo::HttpClientConnectionManager::closeAll() "HttpClientConnectionManager::closeAll()")
    */
    close() {
        try {
            mgr.closeAll();
        } catch (hash<ExceptionInfo> ex) {
            # the manager of the requests to another origin is closed too; the first error is raised (qore#9130)
            try {
                closeOtherManager();
            } catch (hash<ExceptionInfo> ex1) {
            }
            rethrow;
        }
        closeOtherManager();
    }

    # ========================================================================
    # Server Discovery
    # ========================================================================

    #! Retrieves server information
    /** @return the server information as a JSON-LD hash

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getServerInfo() {
        return doGet("/");
    }

    # ========================================================================
    # Logistics Objects
    # ========================================================================

    #! Creates a new logistics object
    /** @param data the logistics object data as JSON-LD
        @return a hash with \c location (URI of created object) and \c headers (response headers)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> createLogisticsObject(hash<auto> data) {
        return doPost("/logistics-objects", data);
    }

    #! Retrieves a logistics object by ID
    /** @param id the logistics object ID (not full URI)
        @param embedded if True, embedded linked objects are resolved
        @param at_time optional point-in-time for historical version

        @return the logistics object as JSON-LD with response metadata

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getLogisticsObject(string id, bool embedded = False, *date at_time) {
        string path = "/logistics-objects/" + id;
        string sep = "?";
        if (embedded) {
            path += sep + "embedded=true";
            sep = "&";
        }
        if (exists at_time) {
            path += sep + "at=" + encode_url(formatIso8601(at_time), True);
        }
        return doGet(path);
    }

    #! Retrieves logistics object metadata via HEAD
    /** @param id the logistics object ID
        @return a hash with response headers (Type, Revision, Latest-Revision, Last-Modified)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getLogisticsObjectMetadata(string id) {
        return doHead("/logistics-objects/" + id);
    }

    # ========================================================================
    # Change Requests
    # ========================================================================

    #! Submits a change request for a logistics object
    /** @param object_id the logistics object ID
        @param operations the patch operations
        @param revision the target revision
        @param description optional description

        @return the URI of the created action request (from Location header)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    string submitChangeRequest(string object_id, list<hash<OneRecordOperation>> operations,
            int revision, *string description) {
        hash<auto> change_body = buildChangeBody(object_id, operations, revision, description);
        hash<auto> result = doPatch("/logistics-objects/" + object_id, change_body);
        return result.headers.location;
    }

    #! Retrieves an action request by ID
    /** @param id the action request ID
        @return the action request as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getActionRequest(string id) {
        return doGet("/action-requests/" + id);
    }

    #! Accepts an action request
    /** @param id the action request ID
        @return the updated action request

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> acceptActionRequest(string id) {
        return doPatch("/action-requests/" + id + "?status=accepted");
    }

    #! Rejects an action request
    /** @param id the action request ID
        @return the updated action request

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> rejectActionRequest(string id) {
        return doPatch("/action-requests/" + id + "?status=rejected");
    }

    #! Revokes an action request
    /** @param id the action request ID

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    revokeActionRequest(string id) {
        doDelete("/action-requests/" + id);
    }

    # ========================================================================
    # Logistics Events
    # ========================================================================

    #! Lists logistics events for a logistics object
    /** @param object_id the logistics object ID
        @return the list of events as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> listLogisticsEvents(string object_id) {
        return doGet("/logistics-objects/" + object_id + "/logistics-events");
    }

    #! Creates a logistics event for a logistics object
    /** @param object_id the logistics object ID
        @param event_data the event data as JSON-LD
        @return a hash with \c location (URI of created event)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> createLogisticsEvent(string object_id, hash<auto> event_data) {
        return doPost("/logistics-objects/" + object_id + "/logistics-events", event_data);
    }

    #! Retrieves a specific logistics event
    /** @param object_id the logistics object ID
        @param event_id the event ID
        @return the event as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getLogisticsEvent(string object_id, string event_id) {
        return doGet("/logistics-objects/" + object_id + "/logistics-events/" + event_id);
    }

    # ========================================================================
    # Audit Trail
    # ========================================================================

    #! Retrieves the audit trail for a logistics object
    /** @param object_id the logistics object ID
        @return the audit trail as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> getAuditTrail(string object_id) {
        return doGet("/logistics-objects/" + object_id + "/audit-trail");
    }

    # ========================================================================
    # Subscriptions
    # ========================================================================

    #! Creates a subscription
    /** @param subscription_data the subscription data as JSON-LD
        @return a hash with \c location (URI of created subscription)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> createSubscription(hash<auto> subscription_data) {
        return doPost("/subscriptions", subscription_data);
    }

    #! Lists subscriptions
    /** @param topic_type optional topic type filter
        @param topic optional topic filter
        @return the subscriptions as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> listSubscriptions(*string topic_type, *string topic) {
        string path = "/subscriptions";
        string sep = "?";
        if (exists topic_type) {
            path += sep + "topicType=" + encode_url(topic_type, True);
            sep = "&";
        }
        if (exists topic) {
            path += sep + "topic=" + encode_url(topic, True);
        }
        return doGet(path);
    }

    # ========================================================================
    # Access Delegations
    # ========================================================================

    #! Creates an access delegation request
    /** @param delegation_data the delegation data as JSON-LD
        @return a hash with \c location (URI of created access delegation)

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    hash<auto> createAccessDelegation(hash<auto> delegation_data) {
        return doPost("/access-delegations", delegation_data);
    }

    # ========================================================================
    # Notifications (callback endpoint)
    # ========================================================================

    #! Sends a notification to a server's notification endpoint
    /** @param notification_url the full URL of the notification endpoint
        @param notification the notification data as JSON-LD

        @throw ONE-RECORD-HTTP-ERROR if the request fails

        @since json 1.12
    */
    sendNotification(string notification_url, hash<auto> notification) {
        string body = make_json(notification);
        hash<auto> push_headers = {
            "Content-Type": MimeTypeOneRecord,
            "Accept": MimeTypeOneRecord,
        };
        hash<auto> resp = getManager(notification_url).request(notification_url, "POST",
            parse_url(notification_url).path ?? "/", push_headers, body, timeout);
        if (resp.status_code < 200 || resp.status_code >= 300) {
            throw "ONE-RECORD-HTTP-ERROR",
                sprintf("notification delivery failed: HTTP %d", resp.status_code);
        }
    }

    # ========================================================================
    # Internal HTTP Methods
    # ========================================================================

    #! Performs an HTTP GET request
    private hash<auto> doGet(string path) {
        return doRequest("GET", path);
    }

    #! Performs an HTTP POST request
    private hash<auto> doPost(string path, hash<auto> body) {
        return doRequest("POST", path, body);
    }

    #! Performs an HTTP PATCH request
    private hash<auto> doPatch(string path, *hash<auto> body) {
        return doRequest("PATCH", path, body);
    }

    #! Performs an HTTP DELETE request
    private doDelete(string path) {
        doRequest("DELETE", path);
    }

    #! Performs an HTTP HEAD request
    private hash<auto> doHead(string path) {
        return doRequest("HEAD", path);
    }

    #! Core HTTP request method
    /** @param method the HTTP method
        @param path the request path
        @param body optional request body
        @return a hash with \c body (parsed JSON-LD), \c headers (response headers)

        @throw ONE-RECORD-HTTP-ERROR if the request fails
    */
    private hash<auto> doRequest(string method, string path, *hash<auto> body) {
        hash<auto> headers = default_headers + {
            "Content-Type": MimeTypeOneRecord,
            "Accept": MimeTypeOneRecord,
        } + getAuthHeaders();

        *string request_body;
        if (exists body) {
            request_body = make_json(body);
        }

        try {
            hash<auto> resp = mgr.request(url, method, url_path + path, headers, request_body, timeout);

            *string response_body;
            if (resp.body.typeCode() == NT_STRING) {
                response_body = resp.body;
            }

            if (resp.status_code >= 400) {
                *hash<auto> error_body;
                if (exists response_body && response_body.val()) {
                    try {
                        error_body = parse_json(response_body, json_peer_parse_options());
                    } catch () {
                        # ignore parse errors for error responses
                    }
                }
                throw "ONE-RECORD-HTTP-ERROR",
                    sprintf("HTTP %d: %s", resp.status_code,
                        exists error_body
                            ? make_json(error_body)
                            : (response_body ?? "")),
                    {"status_code": resp.status_code, "error": error_body};
            }

            hash<auto!> result = {
                "headers": {
                    "status_code": resp.status_code,
                    "type": resp.headers."type",
                    "revision": resp.headers."revision",
                    "latest-revision": resp.headers."latest-revision",
                    "last-modified": resp.headers."last-modified",
                    "location": resp.headers.location,
                    "content-type": resp.headers."content-type",
                },
            };

            if (method != "HEAD" && exists response_body && response_body.val()) {
                result.body = parse_json(response_body, json_peer_parse_options());
            }

            return result;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "ONE-RECORD-HTTP-ERROR") {
                rethrow;
            }
            throw "ONE-RECORD-HTTP-ERROR",
                sprintf("request failed: %s %s: %s: %s", method, mask_diagnostic_url(path), ex.err, ex.desc),
                ex;
        }
    }

    #! Returns the connection manager of a request to the given URL
    /** The verification opt-out, the pinned certificate and the client certificate of the client apply only to the
        origin of its URL: a request to another origin is made with a copy of the client's connection manager that
        verifies its server with the trust options of the client only (qore#9124, qore#9130)
    */
    private:internal HttpClientIo::HttpClientConnectionManager getManager(string target) {
        if (!mgr.hasOriginBoundTlsOptions() || HttpRedirectFollower::isSameOrigin(url, target)) {
            return mgr;
        }
        AutoLock al(other_lck);
        if (!other_mgr) {
            # for the owner of the client: other code may not copy the manager, and the copy would end with it
            makeForOwner("other_mgr");
        }
        return other_mgr;
    }

    #! Makes the manager of the requests to another origin; see @ref HttpClientIo::AbstractOwnedObjects
    private nothing makeOwned(string what) {
        other_mgr = mgr.copyForOtherOrigin({});
    }

    #! Closes the connections of the manager of the requests to another origin, if it was created (qore#9130)
    private:internal closeOtherManager() {
        AutoLock al(other_lck);
        if (other_mgr) {
            other_mgr.closeAll();
        }
    }

    #! Returns authentication headers
    private hash<auto> getAuthHeaders() {
        *string token = getAccessToken();
        if (exists token) {
            return {"Authorization": "Bearer " + token};
        }
        return {};
    }

    #! Gets the current access token, refreshing if needed
    /** @return the bearer token, or NOTHING if no auth is configured
    */
    private *string getAccessToken() {
        AutoLock al(lck);

        # Static token (no OAuth endpoint configured)
        if (exists bearer_token && !exists token_endpoint) {
            return bearer_token;
        }

        # Check if current token is still valid
        if (exists bearer_token && exists token_expiry && now_us() < token_expiry) {
            return bearer_token;
        }

        # Refresh via OAuth if configured
        if (exists token_endpoint && exists client_id && exists client_secret) {
            refreshAccessTokenIntern();
            return bearer_token;
        }

        return bearer_token;
    }

    #! Refreshes the OAuth 2.0 access token via client credentials grant
    /** The token request does not follow HTTP redirects, as a redirect would send the client secret again to its
        target (see @ref restclient_token_redirects), and it is sent only over an encrypted connection or to this host
        (see @ref restclient_token_encryption).

        @note Must be called with \c lck held. The lock is released during the HTTP call
        to avoid blocking other threads, then re-acquired to store the result.
    */
    private refreshAccessTokenIntern() {
        hash<auto> token_response;
        {
            # Release lock during HTTP call to avoid blocking
            lck.unlock();
            # also in a cancelled thread, which gets no lock
            on_exit defer_thread_cancel(sub () { lck.lock(); });
            token_response = requestAccessToken();
        }
        bearer_token = token_response.access_token;
        if (exists token_response.expires_in) {
            # Set expiry with 30 second buffer
            token_expiry = now_us() + seconds(token_response.expires_in - 30);
        }
    }

    #! Requests an access token with the client credentials grant and returns the answer
    /** @throw OAUTH2-TOKEN-URL-NOT-ENCRYPTED the token endpoint is an address without TLS on another host
        @throw ONE-RECORD-AUTH-ERROR the token endpoint gave no token
    */
    private:internal hash<auto> requestAccessToken() {
        # an address without a scheme is reached over https
        if (HttpClientIo::HttpClientConnectionManager::getRequestScheme(parse_url(token_endpoint)).lwr() != "https") {
            RestClient::RestClient::checkTokenRequestEncryption(token_endpoint, token_endpoint, "tokenEndpoint",
                remote_proxy);
        }

        string auth_body = sprintf("grant_type=client_credentials&client_id=%s&client_secret=%s",
            encode_url(client_id, True), encode_url(client_secret, True));

        hash<auto> auth_headers = {
            "Content-Type": "application/x-www-form-urlencoded",
            "Accept": MimeTypeJson,
        };
        # the token request, with the client secret, does not follow redirects, which would send it again to the
        # target of the redirect
        hash<auto> resp = getManager(token_endpoint).request(token_endpoint, "POST",
            parse_url(token_endpoint).path ?? "/", auth_headers, auth_body, timeout, True,
            <HttpClientIo::HttpClientRequestOptions>{"max_redirects": 0});

        if (resp.status_code < 200 || resp.status_code >= 300) {
            throw "ONE-RECORD-AUTH-ERROR",
                sprintf("OAuth token request failed: HTTP %d", resp.status_code);
        }

        *string body_str;
        if (resp.body.typeCode() == NT_STRING) {
            body_str = resp.body;
        }
        if (!exists body_str || !body_str.val()) {
            throw "ONE-RECORD-AUTH-ERROR", "empty OAuth token response";
        }

        hash<auto> token_response = parse_json(body_str, json_peer_parse_options());
        if (!RestClient::RestDiagnostics::isToken(token_response.access_token)) {
            throw "ONE-RECORD-AUTH-ERROR",
                "OAuth token response missing 'access_token' field";
        }
        return token_response;
    }

    #! Builds a change request body in JSON-LD format
    private hash<auto> buildChangeBody(string object_id, list<hash<OneRecordOperation>> operations,
            int revision, *string description) {
        string object_uri = url + "/logistics-objects/" + object_id;

        list<hash<auto>> op_list = ();
        foreach hash<OneRecordOperation> op in (operations) {
            list<hash<auto>> obj_list = ();
            foreach hash<OneRecordOperationObject> obj in (op.o) {
                push obj_list, {
                    "@type": API_TYPE_OPERATION_OBJECT,
                    API_PROP_HAS_DATATYPE: {"@id": obj.hasDatatype},
                    API_PROP_HAS_VALUE: obj.hasValue,
                };
            }
            push op_list, {
                "@type": API_TYPE_OPERATION,
                API_PROP_OP: {"@id": op.op == "ADD" ? API_OP_ADD : API_OP_DELETE},
                API_PROP_S: op.s,
                API_PROP_P: {"@id": op.p},
                API_PROP_O: obj_list,
            };
        }

        hash<auto> change = {
            "@type": API_TYPE_CHANGE,
            API_PROP_HAS_LOGISTICS_OBJECT: {"@id": object_uri},
            API_PROP_HAS_REVISION: {"@type": XSD_NS + "positiveInteger", "@value": string(revision)},
            API_PROP_HAS_OPERATION: op_list,
        };

        if (exists description) {
            change{API_PROP_HAS_DESCRIPTION} = description;
        }

        return change;
    }
}

} # namespace OneRecordClient
