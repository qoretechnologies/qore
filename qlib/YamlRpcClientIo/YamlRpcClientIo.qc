# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file YamlRpcClientIo.qc @brief Pure-Qore YAML-RPC client with async I/O

/*  YamlRpcClientIo.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %YamlRpcClientIo namespace holds all public definitions in the %YamlRpcClientIo module
public namespace YamlRpcClientIo {

#! Pure-Qore YAML-RPC client with async I/O via HttpClientIo
/** This class provides a YAML-RPC client implementation using
    \c HttpClientIo::HttpClientConnectionManager for async I/O with automatic protocol
    negotiation (HTTP/3 &rarr; HTTP/2 &rarr; HTTP/1.1) and connection pooling.

    It matches the API of the \c YamlRpcClient class.

    @par Example:
    @code{.py}
YamlRpcClientIo client("http://localhost:8080/YAML");
auto result = client.call("system.listMethods");
printf("methods: %N\n", result);
client.close();
    @endcode

    @since yaml 1.3
*/
public class YamlRpcClientIo {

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
        #! Default connect timeout (45 seconds, matches native YamlRpcClient)
        const DefaultConnectTimeout = 45000;

        #! Default I/O timeout (45 seconds, matches native YamlRpcClient)
        const DefaultTimeout = 45000;

        #! Default Content-Type header value
        const DefaultContentType = MimeTypeYamlRpc + ";charset=utf-8";

        #! Default Accept header value
        const DefaultAccept = MimeTypeYamlRpc;

        #! Default User-Agent header value
        const DefaultUserAgent = "Qore-YAML-RPC-Client-Io/1.0";
    }

    private {
        #! The server URL (with http/https scheme)
        string url;

        #! The request path extracted from the URL
        string url_path;

        #! Async I/O connection manager for all HTTP requests
        HttpClientIo::HttpClientConnectionManager mgr;

        #! Held while the connection manager is replaced or limited
        Mutex mgr_lck();

        #! Connect timeout in milliseconds
        int connect_timeout;

        #! Transfer timeout in milliseconds
        int io_timeout;

        #! Protocol for the connection manager ("h1", "h2", "h3", or "auto")
        *string http_protocol;

        #! Maximum size in bytes of a response body; 0 = no limit
        int max_response_body_size = 0;

        #! YAML serialization flags
        int yaml_flags = YAML::None;

        #! Logger
        *LoggerInterface logger;

        #! Default headers for all requests; a value is converted to a string, and a list to
        #! a list of strings, which are sent as repeated headers
        hash<string, union<softstring, list<softstring>>> default_headers;
    }

    #! Creates the YamlRpcClientIo with the given URL and options
    /** @param url the URL of the YAML-RPC server; supports \c http://, \c https://,
        \c yamlrpc://, \c yamlrpcs://, \c yamlrpcio://, and \c yamlrpcios:// schemes
        @param opts optional client options:
        - \c connect_timeout: connection timeout in milliseconds (default: 45000)
        - \c timeout: transfer timeout in milliseconds (default: 45000)
        - \c default_path: fallback path when the URL has no path, with or without a leading slash (default: \c "YAML")
        - \c http_protocol: HTTP protocol to use (\c "auto", \c "h1", \c "h2", \c "h3"; default: \c "auto")
        - \c logger: a \c LoggerInterface object for logging
        - \c headers: extra default headers as a hash; a value that is not a string is converted to a string, and
          the elements of a list are sent as repeated headers; a hash, \c NULL or missing value raises
          \c RUNTIME-TYPE-ERROR
        - \c proxy: the URL of an HTTP proxy, ex: \c "http://user:pass@proxy:8080"; all connections of the client are
          made through it, also those made after close(), and the login in the proxy URL is used for the proxy
          (see @ref HttpClientIo::HttpClientConnectionManagerOptions "HttpClientConnectionManagerOptions")
        - the TLS client options of @ref Qore::HTTPClient "HTTPClient" (@ref HttpClientIo::HttpClientTlsOptions
          "HttpClientTlsOptions": \c ssl_verify_cert, \c ssl_ca_file, \c ssl_ca_path, \c ssl_trust_store,
          \c ssl_pinned_cert, \c ssl_cert_path, \c ssl_cert_data, \c ssl_key_path, \c ssl_key_data,
          \c ssl_key_password and the others of the list): they apply to every connection of the client, also after
          close(); the client certificate and key are read when the client is created (see
          @ref ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions()
          "HttpConnection::getAsyncTlsManagerOptions()"; qore#9124)
        - \c flags: YAML serialization flags (default: \c YAML::None)
        - \c max_response_body_size: the maximum size in bytes of a response body, as received and after its
          content encoding is decoded (default: \c 0 = no limit); a larger response fails the call with
          \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE

        @see yamlrpcclientio_urls
        @throw HTTP-ENDPOINT-URL-ERROR the endpoint URL or fallback path is invalid
        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value

        @par Example:
        @code{.py}
YamlRpcClientIo client("http://localhost:8080/YAML", {"timeout": 30000});
        @endcode
    */
    constructor(string url, *hash<auto> opts) {
        # the TLS client options of the caller, checked (qore#9124)
        hash<auto> tls = HttpClientIo::http_client_tls_client_options({"url": url} + opts);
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
        # Map custom schemes to http/https
        self.url = get_http_endpoint_url(mapUrl(url), opts.default_path ?? DefaultYamlRpcPath);
        url_path = get_http_request_target(self.url);

        connect_timeout = opts.connect_timeout ?? DefaultConnectTimeout;
        io_timeout = opts.timeout ?? DefaultTimeout;
        http_protocol = opts.http_protocol;
        max_response_body_size = opts.max_response_body_size ?? 0;
        logger = opts.logger;
        yaml_flags |= opts.flags ?? YAML::None;

        default_headers = {
            "Content-Type": DefaultContentType,
            "Accept": DefaultAccept,
            "User-Agent": DefaultUserAgent,
        };
        if (opts.headers.typeCode() == NT_HASH) {
            default_headers += opts.headers;
        }
        http_mgr_opts = HttpClientIo::http_client_http_manager_options(opts);
        if (!exists http_protocol && http_mgr_opts.protocol) {
            http_protocol = http_mgr_opts.protocol;
        }
        if (*string auth = HttpClientIo::http_client_basic_auth_header(opts, default_headers, self.url)) {
            default_headers."Authorization" = auth;
        }

        mgr = createConnectionManager();
    }

    #! Creates the YamlRpcClientIo from a hash of options (legacy-compatible form)
    /** @param opts options hash; supports the same keys as the primary constructor \c opts parameter,
        plus a required \c url key
        @param no_connect this parameter is accepted for compatibility but ignored; connections
        are established on demand

        @see yamlrpcclientio_urls
        @throw HTTP-ENDPOINT-URL-ERROR the endpoint URL or fallback path is invalid
        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value

        @par Example:
        @code{.py}
YamlRpcClientIo client({"url": "http://localhost:8080/YAML", "timeout": 30000});
        @endcode
    */
    constructor(hash<auto> opts, softbool no_connect = False) {
        # the TLS client options of the caller, checked (qore#9124)
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts);
        if (exists opts.proxy && (opts.proxy.typeCode() != NT_STRING || opts.proxy.val())) {
            proxy_url = opts.proxy;
        }
        # the proof of the code that creates the client, or the one that the trusted creator of the connection that
        # creates it grants, bound to its target, proxy and CA locations (qore#7262, qore#9124, qore#9722)
        creator_proof = HttpClientIo::HttpClientCreatorProof::forClient(opts.url, {
            "proxy": proxy_url,
            "ssl_ca_file": tls.ssl_ca_file,
            "ssl_ca_path": tls.ssl_ca_path,
        });
        # the client certificate and key are read now, by the code that creates the client (qore#9124)
        tls_mgr_opts = ConnectionProvider::HttpConnection::getAsyncTlsManagerOptions(tls);
        string input_url = opts.url ?? "";
        if (!input_url.val()) {
            throw "YAMLRPCCLIENTIO-ERROR", "missing required 'url' option";
        }

        self.url = get_http_endpoint_url(mapUrl(input_url), opts.default_path ?? DefaultYamlRpcPath);
        url_path = get_http_request_target(self.url);

        connect_timeout = opts.connect_timeout ?? DefaultConnectTimeout;
        io_timeout = opts.timeout ?? DefaultTimeout;
        http_protocol = opts.http_protocol;
        max_response_body_size = opts.max_response_body_size ?? 0;
        logger = opts.logger;
        yaml_flags |= opts.flags ?? YAML::None;

        default_headers = {
            "Content-Type": DefaultContentType,
            "Accept": DefaultAccept,
            "User-Agent": DefaultUserAgent,
        };
        if (opts.headers.typeCode() == NT_HASH) {
            default_headers += opts.headers;
        }
        http_mgr_opts = HttpClientIo::http_client_http_manager_options(opts);
        if (!exists http_protocol && http_mgr_opts.protocol) {
            http_protocol = http_mgr_opts.protocol;
        }
        if (*string auth = HttpClientIo::http_client_basic_auth_header(opts, default_headers, self.url)) {
            default_headers."Authorization" = auth;
        }

        mgr = createConnectionManager();
    }

    #! A client cannot be copied: its connections belong to it alone (qore#10009)
    /** To get another client with connections of its own, create one with the same arguments

        @throw COPY-ERROR always

        @since YamlRpcClientIo 1.6
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied, as its connections belong to it alone: create another one",
            self.className());
    }

    #! Destroys the client and cleans up resources
    destructor() {
        try {
            # without a new manager, which a destroyed client does not need
            mgr.closeAll();
        } catch (hash<ExceptionInfo> ex) {
            # a client that restricted code which does not own its connection manager deletes does not close the
            # manager's connections (qore#7828): the manager closes them when it is deleted
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
    }

    #! Calls a remote method taking all arguments after the method name for the method arguments
    /** @param method the YAML-RPC method name to call
        @param ... the arguments to the call

        @return the parsed YAML-RPC response; a hash with a \c result key on success or an \c error
        key on error

        @throw YAML-SERIALIZATION-ERROR cannot serialize value passed
        @throw YAML-PARSE-ERROR syntax error parsing YAML response
        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty or invalid response

        @par Example:
        @code{.py}
auto result = client.call("method.name", arg1, arg2);
        @endcode
    */
    auto call(string method, ...) {
        string body = makeRequest(method, argv, yaml_flags);
        return doRequest(body);
    }

    #! Calls a remote method using a single value after the method name for the method arguments
    /** @param method the YAML-RPC method name to call
        @param args an optional list of arguments (or single argument) for the method

        @return the parsed YAML-RPC response; a hash with a \c result key on success or an \c error
        key on error

        @throw YAML-SERIALIZATION-ERROR cannot serialize value passed
        @throw YAML-PARSE-ERROR syntax error parsing YAML response
        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty or invalid response

        @par Example:
        @code{.py}
auto result = client.callArgs("method.name", arg_list);
        @endcode
    */
    auto callArgs(string method, auto args) {
        string body = makeRequest(method, args, yaml_flags);
        return doRequest(body);
    }

    #! Calls a remote method taking all arguments after the method name; populates a reference hash with debug info
    /** @param info a reference to a hash that provides the following keys on output:
        - \c request: the literal outgoing request body sent
        - \c request_headers: a hash of HTTP headers in the outgoing request
        - \c response_code: the HTTP response status code
        - \c response: the literal response body received from the server
        - \c response_headers: a hash of headers received in the response
        @param method the YAML-RPC method name to call
        @param ... the arguments to the call

        @return the parsed YAML-RPC response; a hash with a \c result key on success or an \c error
        key on error

        @throw YAML-SERIALIZATION-ERROR cannot serialize value passed
        @throw YAML-PARSE-ERROR syntax error parsing YAML response
        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty or invalid response

        @par Example:
        @code{.py}
hash<auto> info;
auto result = client.callWithInfo(\info, "method.name", arg1, arg2);
        @endcode
    */
    auto callWithInfo(reference<hash<auto>> info, string method, ...) {
        string body = makeRequest(method, argv, yaml_flags);
        return doRequestWithInfo(body, \info);
    }

    #! Calls a remote method using a single value for the arguments; populates a reference hash with debug info
    /** @param info a reference to a hash that provides the following keys on output:
        - \c request: the literal outgoing request body sent
        - \c request_headers: a hash of HTTP headers in the outgoing request
        - \c response_code: the HTTP response status code
        - \c response: the literal response body received from the server
        - \c response_headers: a hash of headers received in the response
        @param method the YAML-RPC method name to call
        @param args an optional list of arguments (or single argument) for the method

        @return the parsed YAML-RPC response; a hash with a \c result key on success or an \c error
        key on error

        @throw YAML-SERIALIZATION-ERROR cannot serialize value passed
        @throw YAML-PARSE-ERROR syntax error parsing YAML response
        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty or invalid response

        @par Example:
        @code{.py}
hash<auto> info;
auto result = client.callArgsWithInfo(\info, "method.name", arg_list);
        @endcode
    */
    auto callArgsWithInfo(reference<hash<auto>> info, string method, auto args) {
        string body = makeRequest(method, args, yaml_flags);
        return doRequestWithInfo(body, \info);
    }

    #! Returns the server URL with the selected path, its query, and no fragment
    /** @return the full URL including path
    */
    string getUrl() {
        return url;
    }

    #! Limits the maximum size of a response body for all requests of the client
    /** A maximum size given in the options of the client that is higher than the limit, or that is \c 0 (no limit), is
        lowered to it; a response body that exceeds it raises an exception.  The limit can only be lowered, and applies
        until the client is destroyed, also after @ref close(): a higher limit than the current one has no effect.  Any
        code that has the client can lower the limit, for all users of the client.

        @param limit the limit in bytes, which must be positive

        @par Example
        @code{.py}
client.limitMaxResponseBodySize(10 * 1024 * 1024);
        @endcode

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseBodySizeLimit()

        @since YamlRpcClientIo 1.8
    */
    limitMaxResponseBodySize(int limit) {
        # pinned: the client can be deleted while the call waits
        Mutex lck_pin = mgr_lck;
        AutoLock al(lck_pin);
        mgr.limitMaxResponseBodySize(limit);
    }

    #! Returns the highest maximum size of a response body that the client uses; 0 means any
    /** @return the limit set with @ref limitMaxResponseBodySize(); 0 if there is none

        @since YamlRpcClientIo 1.8
    */
    int getMaxResponseBodySizeLimit() {
        return mgr.getMaxResponseBodySizeLimit();
    }

    #! Closes the client and releases resources
    /** The client can be reused after calling close(); a new connection will be established
        on the next request.

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the client's connection
        manager, such as code that the client is lent to, or may not make a new one; the client is not changed then
    */
    close() {
        # a refusal changes nothing: the client gets its new manager only when the old one can be closed
        # the closure does not keep the manager
        HttpClientIo::HttpClientConnectionManager old = mgr;
        code<nothing()> closer = old.getCloser();
        useConnectionManager(createConnectionManager());
        closer();
    }

    #! Makes a YAML-RPC request string
    /** @param method the remote method name
        @param arg the argument(s) for the method
        @param flags YAML serialization flags (default: \c YAML::None)

        @return the YAML-serialized request string
    */
    static string makeRequest(string method, auto arg, int flags = YAML::None) {
        return make_yaml({"method": method, "params": arg}, flags);
    }

    #! Internal: Sends a YAML-RPC request via HTTP POST and returns the parsed response
    /** @param body the YAML-RPC request body as a string

        @return the parsed YAML-RPC response

        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty response body
    */
    private auto doRequest(string body) {
        hash<auto> resp = mgr.request(url, "POST", url_path, default_headers, body, io_timeout);

        if (resp.status_code < 200 || resp.status_code >= 300) {
            throw "YAMLRPCCLIENTIO-HTTP-ERROR",
                sprintf("HTTP error %d from %s", resp.status_code, mask_diagnostic_url(url));
        }

        if (!resp.body) {
            throw "YAMLRPCCLIENTIO-RESPONSE-ERROR", "empty response body from server";
        }

        return parse_yaml(resp.body, yaml_peer_parse_options(resp.body.size()));
    }

    #! Internal: Sends a YAML-RPC request via HTTP POST, populates debug info, and returns the parsed response
    /** @param body the YAML-RPC request body as a string
        @param info a reference to a hash that will be populated with debug info

        @return the parsed YAML-RPC response

        @throw YAMLRPCCLIENTIO-HTTP-ERROR HTTP error from server
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        @throw YAMLRPCCLIENTIO-RESPONSE-ERROR empty response body
    */
    private auto doRequestWithInfo(string body, reference<hash<auto>> info) {
        info.request = body;
        info.request_headers = {} + default_headers;

        hash<auto> resp = mgr.request(url, "POST", url_path, default_headers, body, io_timeout);

        info.response_code = resp.status_code;
        info.response = resp.body;
        info.response_headers = resp.headers;

        if (resp.status_code < 200 || resp.status_code >= 300) {
            throw "YAMLRPCCLIENTIO-HTTP-ERROR",
                sprintf("HTTP error %d from %s", resp.status_code, mask_diagnostic_url(url));
        }

        if (!resp.body) {
            throw "YAMLRPCCLIENTIO-RESPONSE-ERROR", "empty response body from server";
        }

        return parse_yaml(resp.body, yaml_peer_parse_options(resp.body.size()));
    }

    #! Uses a new connection manager, with the limit that the client has (see limitMaxResponseBodySize())
    /** @param new_mgr the connection manager; it is made before the call, as that can be refused
    */
    private:internal useConnectionManager(HttpClientIo::HttpClientConnectionManager new_mgr) {
        # a limit that is set at the same time is not lost
        Mutex lck_pin = mgr_lck;
        AutoLock al(lck_pin);
        if (*int limit = mgr.getMaxResponseBodySizeLimit()) {
            new_mgr.limitMaxResponseBodySize(limit);
        }
        mgr = new_mgr;
    }

    #! Internal: Creates a new HttpClientConnectionManager
    private HttpClientIo::HttpClientConnectionManager createConnectionManager() {
        # the proof of the code that created the client decides, also for the managers that close() creates again
        # (qore#7262)
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
                "connect_timeout": connect_timeout,
                "request_timeout": io_timeout,
                "protocol": http_protocol ?? "auto",
                "max_response_body_size": max_response_body_size,
            };
        # the caller's TLS client options, for every manager of the client (qore#9124)
        mgr_opts += tls_mgr_opts;
        # HTTP-level connection manager options (qore#9749)
        mgr_opts += http_mgr_opts - "protocol";
        if (proxy_url.val()) {
            mgr_opts.proxy_url = proxy_url;
        }
        return creator_proof
            ? new HttpClientIo::HttpClientConnectionManager(mgr_opts, creator_proof)
            : new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }

    #! Internal: Maps custom URL schemes to http/https
    /** @param input_url the input URL potentially with yamlrpc[s]://, yamlrpcio[s]://, etc.
        @return the URL with http:// or https:// scheme
    */
    private static string mapUrl(string input_url) {
        if (input_url =~ /^yamlrpcios:/) {
            return regex_subst(input_url, "^yamlrpcios:", "https:");
        }
        if (input_url =~ /^yamlrpcio:/) {
            return regex_subst(input_url, "^yamlrpcio:", "http:");
        }
        if (input_url =~ /^yamlrpcs:/) {
            return regex_subst(input_url, "^yamlrpcs:", "https:");
        }
        if (input_url =~ /^yamlrpc:/) {
            return regex_subst(input_url, "^yamlrpc:", "http:");
        }
        return input_url;
    }
}

} # namespace YamlRpcClientIo
