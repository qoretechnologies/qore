# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AgUiConnection.qc AG-UI HTTP agent runner and ConnectionProvider integration

/*  AgUiConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The %AgUi namespace contains all public definitions in the %AgUi module
public namespace AgUi {
#! The body an AG-UI HTTP agent endpoint expects
/** Serialized by @ref agui_run_agent_input_to_wire() and posted as JSON to the agent URL; the
    response is the SSE event stream.
*/
public hashdecl AgUiRunAgentInput {
    #! The conversation thread to run in
    string threadId;

    #! The identifier for this run
    string runId;

    #! The conversation so far
    *list<auto> messages;

    #! The shared state the client holds
    *auto state;

    #! The tools the client makes available to the agent
    *list<auto> tools;

    #! Additional context supplied by the client; sent as the protocol's \c context member
    /** @note named \c ctx here because \c context is a reserved word in Qore and cannot name a
        hashdecl member; @ref agui_run_agent_input_to_wire() renames it on the way out
    */
    *list<auto> ctx;

    #! Application-specific properties passed through to the agent
    *auto forwardedProps;
}

#! Converts a run input to the JSON object an AG-UI endpoint expects
/** Renames @ref AgUiRunAgentInput::ctx "ctx" to the protocol's \c context member and drops
    every member the caller left unset.

    @param input the run input

    @return the wire representation
*/
public hash<auto> sub agui_run_agent_input_to_wire(hash<AgUiRunAgentInput> input) {
    hash<auto> rv = agui_strip_nothing(input - "ctx");
    if (exists input.ctx) {
        rv += {"context": input.ctx};
    }
    return rv;
}

#! Runs an AG-UI agent over HTTP and consumes its event stream
/** Posts an @ref AgUiRunAgentInput to the agent endpoint, then feeds the SSE response to an
    @ref AgUiClient until the run ends.

    @par Example:
    @code{.py}
AgUiHttpAgent agent("https://agent.example.com/api/agent");
hash<AgUiRunState> st = agent.run(<AgUiRunAgentInput>{
    "threadId": "t1",
    "runId": "r1",
    "messages": ({"role": "user", "content": "summarise the last deploy"},),
}, sub (hash<auto> event) {
    printf("%s\n", event.type);
});
printf("%s\n", st.messages{st.messageOrder[0]}.text);
    @endcode
*/
public class AgUiHttpAgent {
    public {
        #! Default time to wait for the next event before giving up
        const DefaultEventTimeout = 60s;
    }

    private {
        #! The agent endpoint URL
        string url;

        #! Connection manager for the agent endpoint
        HttpClientIo::HttpClientConnectionManager mgr;

        #! Additional headers sent with every run
        hash<auto> headers;

        #! Time to wait for the next event before giving up
        timeout event_timeout = DefaultEventTimeout;
    }

    #! Creates the agent runner
    /** @param url the agent endpoint URL; a login in it is sent with every run as HTTP basic authentication, also when
            \a opts has a \c username and \c password, unless the headers have an \c Authorization field, in any case
            (since AgUi 1.5)
        @param opts options for the underlying
            @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager", and the TLS client options
            of @ref Qore::HTTPClient "HTTPClient" (see makeManagerOptions()); the \c proxy option gives the URL of an
            HTTP proxy (ex: \c "http://user:pass@proxy:8080"): all connections are made through it, and the login in
            the proxy URL is used for the proxy
        @param headers additional headers to send with every run
        @note The client creates its @ref HttpClientIo::HttpClientConnectionManager "connection manager" when it is
        constructed, so the code that constructs it must be allowed to create one: code restricted from the \c NETWORK
        functional domain is refused.  The client is caller-scoped: it has no @ref
        HttpClientIo::HttpClientCreatorProof "creator proof" (qore#7262, qore#7295), so trusted code that lends it to
        restricted code lends the connections of its manager to any target, as it created them.  To lend a client of a
        fixed target to restricted code, lend a connection object of the ConnectionProvider module, or a RestClientIo (that
        is not given a shared connection manager), WebSocketClient, JsonRpcClientIo, YamlRpcClientIo, McpClient or A2aClient client, whose managers stay bound to
        the target of the client for the borrower
    */
    constructor(string url, *hash<auto> opts, *hash<auto> headers) {
        self.url = url;
        self.headers = (opts.headers.typeCode() == NT_HASH ? opts.headers : {}) + (headers ?? {});
        if (*string auth = HttpClientIo::http_client_basic_auth_header(opts, self.headers, self.url)) {
            self.headers."Authorization" = auth;
        }
        if (exists opts.timeout) {
            # honor the connection/client timeout option on SSE event reads (qore#9749)
            event_timeout = opts.timeout;
        }
        mgr = new HttpClientIo::HttpClientConnectionManager(makeManagerOptions(opts));
    }

    #! Selects the options the connection manager understands
    /** A connection carries options for the connection layer too (monitoring, ping policy,
        tags), and the manager's option hashdecl rejects any key it does not declare, so the
        set is filtered rather than passed through wholesale.  The TLS client options by the names of
        @ref Qore::HTTPClient "HTTPClient" (@ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions", such as
        \c ssl_verify_cert, \c ssl_pinned_cert, \c ssl_cert_path and \c ssl_key_path) are converted with
        @ref ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions()
        "HttpConnection::getAsyncTlsManagerOptions()" (qore#9124).

        @param opts the caller's options

        @return the subset the connection manager accepts

        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value
    */
    private static hash<HttpClientIo::HttpClientConnectionManagerOptions> makeManagerOptions(
            *hash<auto> opts) {
        hash<HttpClientIo::HttpClientConnectionManagerOptions> rv();
        foreach hash<auto> i in ((opts ?? {}).pairIterator()) {
            if (!rv.hasKey(i.key) || !exists i.value) {
                continue;
            }
            rv{i.key} = i.value;
        }
        # the TLS client options by the names of HTTPClient, which a connection gives: verification, CA
        # certificates, trust store, pinned certificate and client certificate and key (qore#9124)
        rv += ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(opts);
        # forward HTTPClient's "timeout" option to HttpClientConnectionManager's "request_timeout" (qore#9749)
        if (exists opts.timeout && !exists opts.request_timeout) {
            rv.request_timeout = opts.timeout;
        }
        # forward HTTP-level options (max_response_body_size, sensitive_headers, max_redirects, redirect_passthru,
        # assume_encoding, http_version) with validation (qore#9749)
        rv += HttpClientIo::http_client_http_manager_options(opts);
        # forward HTTPClient's "proxy" option to HttpClientConnectionManager's "proxy_url" (qore#9722)
        if (exists opts.proxy && (opts.proxy.typeCode() != NT_STRING || opts.proxy.val())) {
            rv.proxy_url = opts.proxy;
        }
        return rv;
    }

    #! Sets how long to wait for the next event before giving up
    /** @param t the timeout
    */
    setEventTimeout(timeout t) {
        event_timeout = t;
    }

    #! Limits the maximum size of an event of the agent, and of a response body of the connection manager
    /** An event that exceeds the limit raises an exception; without a limit, the maximum size of an event is
        @ref HttpClientStreamingIo::DefaultMaxEventSize "DefaultMaxEventSize".  The limit can only be lowered: a higher
        limit than the current one has no effect.  Any code that has the agent runner can lower the limit, for all its
        users.

        @param limit the limit in bytes, which must be positive

        @par Example
        @code{.py}
agent.limitMaxResponseBodySize(10 * 1024 * 1024);
        @endcode

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseBodySizeLimit()

        @since AgUi 1.8
    */
    limitMaxResponseBodySize(int limit) {
        mgr.limitMaxResponseBodySize(limit);
    }

    #! Returns the highest maximum size of an event and of a response body; 0 means any
    /** @return the limit set with @ref limitMaxResponseBodySize(); 0 if there is none

        @since AgUi 1.8
    */
    int getMaxResponseBodySizeLimit() {
        return mgr.getMaxResponseBodySizeLimit();
    }

    #! Returns the agent endpoint URL
    string getUrl() {
        return url;
    }

    #! Runs the agent and consumes its event stream to completion
    /** @param input the run input
        @param event_cb called with each event as it arrives
        @param record whether the returned client should keep every event

        @return the reconstructed run state

        @throw AGUI-RUN-ERROR the endpoint answered with a non-200 status, or the stream ended
            before the run did
        @throw AGUI-PARSE-ERROR the endpoint sent a frame that is not a valid AG-UI event
    */
    hash<AgUiRunState> run(hash<AgUiRunAgentInput> input, *code<nothing(hash<auto>)> event_cb,
            bool record = False) {
        AgUiClient client(event_cb, record);
        runIntern(input, client);
        return client.getRunState();
    }

    #! Runs the agent, feeding events to a caller-supplied client
    /** Use this instead of @ref run() to keep the client (and therefore the accumulated state)
        across several runs on the same thread.

        @param input the run input; see @ref AgUiRunAgentInput
        @param client the client to feed

        @throw AGUI-RUN-ERROR the endpoint answered with a non-200 status, or the stream ended
            before the run did
    */
    runIntern(hash<AgUiRunAgentInput> input, AgUiClient client) {
        # the login of the URL, if any (qore#9841)
        hash<auto> hdr = HttpClientIo::HttpClientConnectionManager::addUrlLogin(url, headers + {
            "Accept": MimeTypeSse,
            "Content-Type": MimeTypeJson,
        });
        HttpClientIo::HttpClientStreamHandle stream = mgr.acquireAndStartStreaming(
            url, "POST", getPath(), hdr, False,
            make_json(agui_run_agent_input_to_wire(input)));
        on_exit stream.cancel();

        HttpClientStreamingIo::SseStreamReader reader(stream, NOTHING, NOTHING,
            HttpClientIo::http_client_limit_body_size(HttpClientStreamingIo::DefaultMaxEventSize,
                getMaxResponseBodySizeLimit()));
        # an error response has no events: it is not a stream that ended (qore#9770)
        *int status = reader.waitForResponse(event_timeout);
        if (exists status && status != 200) {
            throw "AGUI-RUN-ERROR", sprintf("the AG-UI endpoint answered with HTTP status %d", status);
        }
        while (exists status) {
            *hash<SseMessageInfo> evt = reader.readEvent(event_timeout);
            if (!evt) {
                break;
            }
            if (!evt.data.val()) {
                # comment / keep-alive frame
                continue;
            }
            # SseStreamReader has already unframed the event; hand the payload straight to the
            # client rather than re-serialising it into an SSE frame just to parse it again
            auto v = parse_json(evt.data, json_peer_parse_options());
            if (v.typeCode() != NT_HASH) {
                throw "AGUI-PARSE-ERROR", sprintf("AG-UI event decoded to type %y; expecting a "
                    "JSON object", v.fullType());
            }
            client.processEvent(v);
            if (client.isFinished()) {
                return;
            }
        }
        if (!client.isFinished()) {
            throw "AGUI-RUN-ERROR", sprintf("the AG-UI event stream from %y ended before the "
                "run did; no %s or %s event was received", mask_diagnostic_url(url), AGUI_RunFinished,
                AGUI_RunError);
        }
    }

    #! Returns the request target from the endpoint URL: its path and query, encoded, without any fragment, and always
    #! starting with "/" (qore#9089)
    private string getPath() {
        return Util::get_http_request_target(url);
    }
}

#! Class for AG-UI agent connections; returns @ref AgUiHttpAgent objects
/** Supports the same options as
    @ref ConnectionProvider::HttpConnection "HttpConnection".
*/
public class AgUiConnection inherits ConnectionProvider::HttpBasedConnection {
    public {
        #! Real options for creating the agent runner
        hash<auto> real_opts;

        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("AgUi",
            "AgUiConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "AG-UI connection",
            "short_desc": "A connection to an AG-UI agent endpoint",
            "desc": "A connection to an agent that speaks the AG-UI (Agent User Interaction) "
                "protocol: a POST of a run input returns a Server-Sent Events stream of "
                "agent events",
            "cls": Class::forName("AgUi::AgUiConnection"),
            # AgUiHttpAgent uses streaming SSE (acquireAndStartStreaming + SseStreamReader), not whole-body
            # request() or redirect following, so omit max_redirects, redirect_passthru, max_response_body_size,
            # and assume_encoding (qore#9749)
            "options": ConnectionProvider::HttpConnection::ConnectionScheme.options
                - ConnectionProvider::HttpConnection::HttpClientIoUnsupportedOptionNames
                - ("assume_encoding", "max_redirects", "max_response_body_size", "redirect_passthru"),
            "schemes": {
                "agui": True,
                "aguis": True,
            },
            "base_scheme_map": {
                "http": "agui",
                "https": "aguis",
            },
        });
    }

    #! Creates the AgUiConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes
        @param options connection options
    */
    constructor(string name, string description, string url, hash<auto> attributes = {},
            hash<auto> options = {})
            : ConnectionProvider::HttpBasedConnection(name, description, url, attributes,
                options) {
        real_opts = opts;
    }

    #! Creates the object from a configuration hash
    /** @param config the connection configuration
        @param attr optional connection attributes
    */
    constructor(hash<auto> config, *hash<auto> attr)
            : ConnectionProvider::HttpBasedConnection(config, attr) {
        real_opts = opts;
    }

    #! Returns \c "agui"
    string getType() {
        return "agui";
    }

    #! Returns an @ref AgUiHttpAgent object
    /** @param connect ignored: an AG-UI endpoint has nothing to connect to until a run is
            posted, so there is no handshake to perform here
        @param rtopts this connection type accepts no runtime options

        @return an @ref AgUiHttpAgent object
    */
    private AgUiHttpAgent getImpl(bool connect = True, *hash<auto> rtopts) {
        string http_url = real_url;
        if (http_url =~ /^agui:/) {
            http_url = regex_subst(http_url, "^agui:", "http:");
        } else if (http_url =~ /^aguis:/) {
            http_url = regex_subst(http_url, "^aguis:", "https:");
        }
        return new AgUiHttpAgent(http_url, bindEnvReferences(real_opts));
    }

    #! Returns an AG-UI HTTP agent backed by HttpClientIo
    /** @param connect ignored; requests are made when an agent run is started
        @param rtopts this connection type does not accept runtime options

        @return an async-I/O-capable @ref AgUiHttpAgent object
    */
    private AgUiHttpAgent getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return getImpl(connect, rtopts);
    }

    private bool usesConnectOnlyPing() {
        return True;
    }

    #! Returns @ref False: the client is an asynchronous one, which reads its CA certificates when it connects
    private bool syncClientNeedsFileAccess() {
        return False;
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns @ref True "True": the clients replace the environment variable references in the file locations
    private bool keepsEnvReferences() {
        return True;
    }
}
}
