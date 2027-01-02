# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore HttpBasedConnection class definition

/*  HttpBasedConnection.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! The ConnectionProvider namespace
/** All public declarations in the %ConnectionProvider module are defined in this namespace
*/
public namespace ConnectionProvider {
#! Options for @ref HttpClientIoPollOperation
/** @since ConnectionProvider 3.1
*/
public hashdecl HttpClientIoPollOptions {
    #! The goal of the operation as returned by @ref HttpClientIoPollOperation::getGoal()
    string goal = "http-request";

    #! If @ref True, only a connection is established and no request is sent
    /** The output is then a hash with the \c url and \c protocol keys
    */
    bool connect_only = False;

    #! If @ref True, the operation completes once the final response headers have been received
    /** The response body is not read and the stream is canceled; use for long-lived streaming responses such as
        Server-Sent Events or protocol upgrades
    */
    bool headers_only = False;

    #! If @ref True, the request body stays open for bidirectional streaming
    /** Required for an extended \c CONNECT request (RFC 8441 / RFC 9220) with \c headers_only
    */
    bool body_streaming = False;

    #! The maximum number of redirects to follow
    int max_redirects = 5;

    #! If @ref True, redirect responses are returned instead of followed
    bool redirect_passthru = False;

    #! The time in milliseconds to wait for the response; 0 means the connection manager's request timeout
    int timeout_ms = 0;

    #! The number of failed connection attempts retried; if not set, the connection manager's
    #! \c max_request_retries value is used
    *int max_connect_retries;

    #! The character encoding of text responses without a \c charset
    /** ISO-8859-1 is the default character set of text media types in HTTP/1.1 (RFC 2616), as assumed by
        @ref Qore::HTTPClient "HTTPClient"
    */
    string assume_encoding = "ISO-8859-1";

    #! Additional credential-bearing header names stripped on cross-origin redirects
    *list<string> sensitive_headers;

    #! The request target (a path with any query), given separately from the URL of the operation
    /** If set, only the scheme, host, and port of the URL are used, and the target is never parsed as part of a
        URL, so a \c ":" or an \c "\@" in it cannot change the host that the request is sent to; see the \c path
        option of @ref HttpClientIo::HttpClientRequestPollOptions "HttpClientRequestPollOptions" (qore#8827)

        @since ConnectionProvider 3.1
    */
    *string path;
}

#! A non-blocking HTTP request made with an HttpClientIo connection manager
/** Supports HTTP/1.1, HTTP/2, and HTTP/3 as negotiated by the
    @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager".

    No blocking I/O is performed on the calling thread: connection readiness is waited for with the connection
    manager's event notifiers, and the response is read from the stream as it arrives, so the operation can be
    driven by @ref Qore::Socket::poll() "Socket::poll()" or submitted to an async I/O controller.

    The output is a hash with the following keys, compatible with the output of the
    @ref Qore::HTTPClient::startPollSendRecv() "HTTPClient::startPollSendRecv()" operation:
    - \c code: the HTTP status code
    - \c status_code: the HTTP status code
    - \c status_message: the HTTP status message
    - \c http_version: the HTTP version of the response
    - \c protocol: the protocol of the connection (\c "HTTP/1.1", \c "HTTP/2", or \c "HTTP/3")
    - \c headers: the response headers with lower-case names
    - \c effective_url: the URL of the request that produced the response
    - \c redirects: a list of hashes, one for each redirect followed
    - \c info: a hash with the \c response-headers (lower-case names plus \c status_code, \c status_message,
      and \c http_version), \c response-headers-raw, \c response-uri, \c request-uri, \c effective-url, and
      optionally \c redirects, \c body-content-type, \c charset, and \c response-body keys
    - \c request-headers: the headers sent with the request
    - \c response-body: the response body, if any: a string for text responses, otherwise a binary; not present
      in \c headers_only mode

    With the \c connect_only option the output is a hash with the \c url (the origin) and \c protocol keys once the
    connection is ready.

    Subclasses can validate the response by reimplementing @ref validateResponse().

    The request is made with @ref HttpClientIo::HttpClientRequestPollOperation "HttpClientRequestPollOperation",
    which follows redirects and uses the cookie jar of the connection manager like
    @ref HttpClientIo::HttpClientConnectionManager::request() "HttpClientConnectionManager::request()".

    @since ConnectionProvider 3.1
*/
public class HttpClientIoPollOperation inherits HttpClientIo::HttpClientRequestPollOperation, GivenPathsUser {
    private {
        #! An optional logger
        *Logger::LoggerInterface logger;
    }

    #! Returns the argument of an exception raised for the output of a request, with its credentials masked
    /** The exception of a ping can be logged, as by
        @ref ConnectionProvider::PollingConnectionMonitor "PollingConnectionMonitor" and its subclasses, so the
        output is masked, failing closed:
        - \c code, \c status_code, \c http_version and \c protocol are given as they are when they are an integer,
          masked with @ref HttpServer::http_mask_data() "http_mask_data()" when they are a string, and masked with
          @ref HttpServer::http_mask_value() "http_mask_value()" when they have any other type
        - the query of \c effective_url is masked with @ref HttpServer::http_mask_url() "http_mask_url()"
        - \c response-body (also in \c info) is described with
          @ref HttpServer::http_get_value_summary() "http_get_value_summary()", without its data
        - the \c Host and \c :authority values of \c headers and \c request-headers (also in \c info and in the
          entries of \c redirects) are masked with
          @ref HttpServer::http_mask_host_headers() "http_mask_host_headers()" if their host can hold credentials
          (since ConnectionProvider 3.19)
        - the other keys, such as \c headers (with \c Set-Cookie and \c Location), \c request-headers (with
          \c Authorization), \c status_message, \c redirects, \c info and any key that is not known, are masked
          together as one hash with @ref HttpServer::http_mask_value() "http_mask_value()", so that a key with a
          sensitive name (such as \c password) has its value masked and a key that is not valid text is masked
          too

        @param output the output of the request (see @ref HttpClientIo::HttpClientRequestPollOperation "the output of
        an HTTP request")

        @return the output with its credentials masked; if it cannot be masked, only its status code

        @note this method does not throw exceptions

        @since ConnectionProvider 3.2
    */
    static hash<auto> getMaskedErrorArg(hash<auto> output) {
        try {
            # the keys that are given as they are when they are an integer
            list<string> plain_keys = ("code", "status_code", "http_version", "protocol");
            hash<auto> rv = {};
            foreach string key in (plain_keys) {
                if (!output.hasKey(key)) {
                    continue;
                }
                auto v = output{key};
                switch (v.typeCode()) {
                    case NT_INT:
                        rv{key} = v;
                        break;
                    case NT_STRING:
                        rv{key} = http_mask_data(v);
                        break;
                    default:
                        rv{key} = http_mask_value(v);
                        break;
                }
            }
            if (output.hasKey("effective_url")) {
                rv.effective_url = output.effective_url.typeCode() == NT_STRING
                    ? http_mask_url(get_masked_url(output.effective_url))
                    : http_mask_value(output.effective_url);
            }
            if (output.hasKey("response-body")) {
                rv."response-body" = http_get_value_summary(output."response-body");
            }
            # new hashes without the type of the caller's hashes ({} + ...): a copy keeps the type (ex:
            # hash<string, hash<string, int>>), which a masked value may not have
            hash<auto> rest = {} + (output - (plain_keys + ("effective_url", "response-body")));
            if (rest.info.typeCode() == NT_HASH) {
                hash<auto> rinfo = {} + rest.info;
                if (rinfo.hasKey("response-body")) {
                    rinfo."response-body" = http_get_value_summary(rinfo."response-body");
                }
                foreach string k in (keys rinfo) {
                    if (rinfo{k}.typeCode() == NT_STRING) {
                        if (k == "request-uri") {
                            rinfo{k} = http_mask_url(rinfo{k});
                        } else if (k == "effective-url" || k =~ /^redirect-[0-9]+$/) {
                            rinfo{k} = http_mask_url(get_masked_url(rinfo{k}));
                        }
                    }
                }
                # the Host header of the request gives the host of the URL, which can hold credentials (qore#9640)
                foreach string hk in ("headers", "request-headers") {
                    if (rinfo.hasKey(hk)) {
                        rinfo{hk} = http_mask_host_headers(rinfo{hk});
                    }
                }
                if (rinfo.redirects.typeCode() == NT_LIST) {
                    rinfo.redirects = map HttpClientIoPollOperation::maskRedirectInfo($1), rinfo.redirects;
                }
                rest.info = rinfo;
            }
            foreach string hk in ("headers", "request-headers") {
                if (rest.hasKey(hk)) {
                    rest{hk} = http_mask_host_headers(rest{hk});
                }
            }
            if (rest.redirects.typeCode() == NT_LIST) {
                rest.redirects = map HttpClientIoPollOperation::maskRedirectInfo($1), rest.redirects;
            }
            return rv + http_mask_value(rest);
        } catch () {
            return {"code": output.code.typeCode() == NT_INT ? output.code : NOTHING};
        }
    }

    #! Masks single-URL fields and Location headers of a redirect entry via get_masked_url() before http_mask_url()
    private static auto maskRedirectInfo(auto r) {
        if (r.typeCode() != NT_HASH) {
            return r;
        }
        # a new hash<auto> ({} + ...): a copy keeps the type of the caller's hash (ex: hash<string, int>), which a
        # masked value may not have, and this method does not throw
        hash<auto> rv = {} + r;
        foreach string k in ("request_url", "target_url", "location") {
            if (rv{k}.typeCode() == NT_STRING) {
                rv{k} = http_mask_url(get_masked_url(rv{k}));
            }
        }
        if (rv.headers.typeCode() == NT_HASH) {
            hash<auto> hdrs = rv.headers;
            foreach string hk in (keys hdrs) {
                string lhk = hk.lwr();
                if (lhk == "location" || lhk == "content-location") {
                    if (hdrs{hk}.typeCode() == NT_STRING) {
                        hdrs{hk} = http_mask_url(get_masked_url(hdrs{hk}));
                    } else if (hdrs{hk}.typeCode() == NT_LIST) {
                        hdrs{hk} = map $1.typeCode() == NT_STRING ? http_mask_url(get_masked_url($1)) : $1, hdrs{hk};
                    }
                }
            }
            rv.headers = http_mask_host_headers(hdrs);
        }
        return rv;
    }

    #! Creates the operation; no I/O is performed until @ref continuePoll() is called
    /** @param mgr the connection manager to use; the operation does not close it
        @param url the absolute URL of the request, including any path and query
        @param method the HTTP method
        @param headers request headers
        @param body the request body, if any
        @param opts options for the operation
        @param logger an optional logger

        @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
    */
    constructor(HttpClientIo::HttpClientConnectionManager mgr, string url, string method = "GET",
            *hash<auto> headers, *data body, *hash<HttpClientIoPollOptions> opts, *Logger::LoggerInterface logger)
            : HttpClientIo::HttpClientRequestPollOperation(mgr, HttpClientIoPollOperation::checkUrl(url), method,
                headers, body, HttpClientIoPollOperation::getRequestOptions(opts ?? <HttpClientIoPollOptions>{})) {
        self.logger = logger;
    }

    #! Continues the operation; see @ref HttpClientIo::HttpClientRequestPollOperation::continuePoll()
    *hash<SocketPollInfo> continuePoll() {
        try {
            return HttpClientRequestPollOperation::continuePoll();
        } catch (hash<ExceptionInfo> ex) {
            throwGivenPathError(ex);
            rethrow;
        }
    }

    #! Returns the state: \c "connecting", \c "receiving", \c "completed", or \c "aborted"
    string getState() {
        string state = HttpClientRequestPollOperation::getState();
        return state == HttpClientRequestPollOperation::ST_COMPLETE ? "completed" : state;
    }

    #! Validates the output before it is made available
    /** The base class implementation does nothing; called with the operation's lock held

        @param output the output of the operation

        @note an exception raised here aborts the operation and is raised by @ref continuePoll()
    */
    private validateResponse(hash<auto> output) {
    }

    #! Returns operation options for the given HTTP connection options
    /** @param goal the goal of the operation
        @param http_opts @ref HttpConnection options; the \c max_redirects, \c redirect_passthru, \c timeout, and
        \c assume_encoding options are used
        @param max_connect_retries the number of failed connection attempts retried; if not set, the connection
        manager's \c max_request_retries value is used

        @return the options for the operation
    */
    static hash<HttpClientIoPollOptions> getOptions(string goal, *hash<auto> http_opts, *int max_connect_retries) {
        hash<HttpClientIoPollOptions> rv = <HttpClientIoPollOptions>{
            "goal": goal,
            "redirect_passthru": exists http_opts.redirect_passthru
                && HttpClientIo::http_client_bool_option("redirect_passthru", http_opts.redirect_passthru),
        };
        if (exists http_opts.max_redirects) {
            rv.max_redirects = http_opts.max_redirects;
        }
        if (http_opts.timeout) {
            # the option may be given as a relative date or as an integer number of milliseconds
            timeout timeout_ms = http_opts.timeout;
            rv.timeout_ms = timeout_ms;
        }
        if (http_opts.assume_encoding) {
            rv.assume_encoding = http_opts.assume_encoding;
        }
        if (exists max_connect_retries) {
            rv.max_connect_retries = max_connect_retries;
        }
        if (exists http_opts.sensitive_headers) {
            list<string> sh = ();
            foreach auto h in (http_opts.sensitive_headers) {
                if (h.typeCode() == NT_STRING && h.val()) {
                    sh += h;
                }
            }
            if (sh) {
                rv.sensitive_headers = sh;
            }
        }
        return rv;
    }

    #! Returns the absolute URL of a request
    /** @param base_url the URL of the connection
        @param path the request path; a relative path is appended to any path in \a base_url, an absolute path
        replaces it, and an absolute URL is returned unchanged

        @return the absolute URL of the request
    */
    static string getRequestUrl(string base_url, string path) {
        hash<auto> req = HttpClientIoPollOperation::getRequestParts(base_url, path);
        return exists req.path ? req.url + req.path : req.url;
    }

    #! Returns the URL and the request target of a request, which are given to the operation separately
    /** @param base_url the URL of the connection
        @param path the request path; a relative path is appended to any path in \a base_url, an absolute path
        replaces it, and an absolute URL is used as the URL of the request

        @return a hash with the \c url key, the origin of \a base_url or the absolute URL in \a path, and the
        \c path key, the request target if \a path is not an absolute URL; the target is never joined to the origin
        and parsed with it, where a \c ":" and an \c "\@" in it could be read as user information and the text
        after the \c "\@" as the host (qore#8827)

        @since ConnectionProvider 3.1
    */
    static hash<auto> getRequestParts(string base_url, string path) {
        if (path =~ /^https?:\/\//i) {
            return {"url": path};
        }
        hash<auto> target = HttpClientIoPollOperation::splitUrl(base_url);
        if (path[0] != "/") {
            string base_path = parse_url(base_url).path ?? "/";
            if (base_path[-1] != "/") {
                base_path += "/";
            }
            path = base_path + path;
        }
        return {
            "url": target.origin,
            "path": path,
        };
    }

    #! Returns the options of a request with the request target given separately
    /** @param opts the options of the operation
        @param req the URL and request target as returned by @ref getRequestParts()

        @return \a opts with the \c path option set to the request target, if any
    */
    private static hash<HttpClientIoPollOptions> getTargetOptions(hash<HttpClientIoPollOptions> opts,
            hash<auto> req) {
        if (exists req.path) {
            opts.path = req.path;
        }
        return opts;
    }

    #! Returns request headers for the given HTTP connection options
    /** @param url the URL of the connection; any user information is used for HTTP basic authentication
        @param http_opts @ref HttpConnection options; the \c headers option gives headers sent with the request, and
        the \c username and \c password options are used for HTTP basic authentication if \a url has no user
        information
        @param headers additional headers, overriding headers from \a http_opts

        @return the request headers
    */
    static hash<auto> getRequestHeaders(string url, *hash<auto> http_opts, *hash<auto> headers) {
        hash<auto> rv = {};
        if (http_opts.headers.typeCode() == NT_HASH) {
            rv += http_opts.headers;
        }
        rv += headers;
        if (!(map 1, keys rv, $1.lwr() == "authorization")) {
            hash<UrlInfo> u = parse_url(url);
            # the user information of a URL is percent-decoded (RFC 3986 section 3.2.1; qore#9200)
            *string username = decode_url_userinfo(u.username);
            *string password = decode_url_userinfo(u.password, True);
            if (!username.val() && !password.val()) {
                username = http_opts.username;
                password = http_opts.password;
            }
            if (username.val() || password.val()) {
                rv.Authorization = "Basic " + make_base64_string(sprintf("%s:%s", username ?? "", password ?? ""));
            }
        }
        return rv;
    }

    #! Returns the request body
    /** @param method the HTTP method
        @param body the body

        @return the body, or @ref nothing for \c GET requests

        @throw HTTP-CLIENT-BODY-ERROR the body is not a string or binary value
    */
    static *data getRequestBody(string method, auto body) {
        if (method == "GET") {
            return;
        }
        switch (body.typeCode()) {
            case NT_NOTHING:
            case NT_STRING:
            case NT_BINARY:
                return body;
        }
        throw "HTTP-CLIENT-BODY-ERROR", sprintf("cannot send a request body of type %y; expecting \"string\" or "
            "\"binary\"", body.fullType());
    }

    #! Returns the origin (scheme, host, and port) and the request path of the given URL
    /** @param url an absolute URL

        @return a hash with the \c origin and \c path keys

        @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
    */
    static hash<auto> splitUrl(string url) {
        # the origin and the path come from the reading of the URL that gives the user information of the request
        # (getRequestHeaders()), in the URL parse mode in effect (qore#8827)
        # the scheme is checked first, as the text of the URL gives it, so that a URL with another scheme is refused
        # for its scheme also if parse_url() refuses it (ex: for its port)
        *string scheme = (url =~ x/^([A-Za-z][A-Za-z0-9+.-]*):\/\//)[0];
        if (exists scheme) {
            scheme = scheme.lwr();
            if (scheme != "http" && scheme != "https") {
                throw "HTTP-CLIENT-URL-ERROR", sprintf("URL %y has unsupported scheme %y; expecting \"http\" or "
                    "\"https\"", http_mask_url(get_masked_url(url)), scheme);
            }
        }
        *hash<HttpUrlReading> r;
        if (exists scheme) {
            try {
                r = get_http_url_reading(url);
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        if (!r) {
            # a URL that parse_url() refuses is not given in any form, as the credentials in it cannot be found
            # reliably (qore#8959)
            throw "HTTP-CLIENT-URL-ERROR", sprintf("URL %y has no host",
                http_mask_url(get_masked_url(url)));
        }
        # user information is never part of the origin
        string path = HttpClientIoPollOperation::encodeRequestTarget(r.target);
        if (path !~ /^\//) {
            path = "/" + path;
        }
        return {
            "origin": r.origin,
            "path": path,
        };
    }

    #! Percent-encodes characters that are not valid in a request target
    /** @param target the request target

        @return the request target with invalid characters percent-encoded
    */
    static string encodeRequestTarget(string target) {
        return HttpUtil::HttpRedirectFollower::encodeTarget(target);
    }

    #! Raises an error of the transport with the error code documented for HTTP clients
    /** @param ex the error

        - \c HTTPCLIENT-TIMEOUT is raised as \c SOCKET-TIMEOUT
        - \c HTTPCLIENT-CONNECT-ERROR caused by a connection that failed is raised with the error of the
          connection, for example \c SOCKET-CONNECT-ERROR
        - other errors are raised unchanged
    */
    static rethrowError(hash<ExceptionInfo> ex) {
        if (ex.err == "HTTPCLIENT-TIMEOUT") {
            throw "SOCKET-TIMEOUT", ex.desc, ex.arg;
        }
        if (*hash<ExceptionInfo> conn_err = HttpClientIoPollOperation::getConnectionError(ex)) {
            throw conn_err.err, conn_err.desc, conn_err.arg;
        }
        throw ex.err, ex.desc, ex.arg;
    }

    #! Returns the error of the connection that caused an \c HTTPCLIENT-CONNECT-ERROR, if it is a \c SOCKET-* error
    /** The error of an earlier attempt that the error names (\c last_attempt_error, qore#9114) is kept: the
        description of the connection's error ends with <tt>"; the attempt before failed with <err>: <desc>"</tt>, and
        its argument has \c last_attempt_error

        @param ex the error

        @return the error of the connection, or @ref nothing if \a ex is not an \c HTTPCLIENT-CONNECT-ERROR caused by a
        \c SOCKET-* error
    */
    private static *hash<ExceptionInfo> getConnectionError(hash<ExceptionInfo> ex) {
        if (ex.err != "HTTPCLIENT-CONNECT-ERROR" || ex.arg.typeCode() != NT_HASH || ex.arg.err.typeCode() != NT_STRING
            || ex.arg.err !~ /^SOCKET-/) {
            return;
        }
        hash<ExceptionInfo> rv = <ExceptionInfo>{
            "err": ex.arg.err,
            "desc": ex.arg.desc ?? ex.desc,
            "arg": ex.arg.arg,
        };
        if (ex.arg.last_attempt_error.typeCode() == NT_HASH) {
            hash<ExceptionInfo> before = <ExceptionInfo>{
                "err": ex.arg.last_attempt_error.err ?? "UNKNOWN",
                "desc": ex.arg.last_attempt_error.desc ?? "unknown",
                "arg": ex.arg.last_attempt_error.arg,
            };
            rv.desc = HttpClientIo::HttpClientConnectionManager::getRetriedTimeoutDesc(rv.desc, before);
            rv.arg = HttpClientIo::HttpClientConnectionManager::getRetriedTimeoutArg(rv.arg, before);
        }
        return rv;
    }

    #! Returns the URL of a request after checking that it has a host and an \c http or \c https scheme
    /** @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
    */
    private static string checkUrl(string url) {
        HttpClientIoPollOperation::splitUrl(url);
        return url;
    }

    #! Returns the options of the HttpClientIo request for the given options
    private static hash<HttpClientRequestPollOptions> getRequestOptions(hash<HttpClientIoPollOptions> opts) {
        hash<HttpClientRequestPollOptions> rv = <HttpClientRequestPollOptions>{
            "goal": opts.goal,
            "connect_only": opts.connect_only,
            "headers_only": opts.headers_only,
            "body_streaming": opts.body_streaming,
            "max_redirects": opts.max_redirects,
            "redirect_passthru": opts.redirect_passthru,
            "timeout": opts.timeout_ms,
            "assume_encoding": opts.assume_encoding,
        };
        if (exists opts.path) {
            rv.path = opts.path;
        }
        if (exists opts.max_connect_retries) {
            rv.max_connect_retries = opts.max_connect_retries;
        }
        if (opts.sensitive_headers) {
            rv.sensitive_headers = opts.sensitive_headers;
        }
        return rv;
    }

    #! Reports errors with the error codes documented for HTTP clients; see @ref rethrowError()
    private hash<ExceptionInfo> translateError(hash<ExceptionInfo> ex) {
        if (ex.err == "HTTPCLIENT-TIMEOUT") {
            ex.err = "SOCKET-TIMEOUT";
            return ex;
        }
        return HttpClientIoPollOperation::getConnectionError(ex) ?? ex;
    }

    #! Returns the output of a connect-only operation after validating it
    private auto buildConnectOutput(string url, *string protocol) {
        hash<auto> rv = {
            "url": url,
        };
        if (protocol) {
            rv.protocol = protocol;
        }
        validateResponse(rv);
        return rv;
    }

    #! Returns the output for a response in the format of @ref Qore::HTTPClient "HTTPClient" poll operations
    private auto buildOutput(hash<HttpClientResponseInfo> resp) {
        int code = resp.status_code;
        string http_version = resp.http_version ?? HttpClientIoPollOperation::getHttpVersion(resp.protocol);
        string status_message = resp.status_message ?? "";
        hash<auto> hdrs = resp.headers;
        # the URLs are masked only if they are logged (qore#9192)
        if (logger && resp.redirects && logger.isDebugEnabled()) {
            foreach hash<HttpRedirectInfo> r in (resp.redirects) {
                logger.debug("%s: followed redirect %d from %y to %y", opts.goal, r.status_code,
                    http_mask_url(get_masked_url(r.request_url)), http_mask_url(get_masked_url(r.target_url)));
            }
        }
        hash<auto> info = {
            "response-headers": hdrs + {
                "status_code": code,
                "status_message": status_message,
                "http_version": http_version,
            },
            "response-headers-raw": resp.headers_raw ?? hdrs,
            "response-uri": trim(sprintf("HTTP/%s %d %s", http_version, code, status_message)),
            "request-uri": sprintf("%s %s HTTP/%s", rf.getMethod(), rf.getPath(), http_version),
            "effective-url": resp.effective_url,
        };
        if (resp.content_type) {
            info."body-content-type" = mime_get_base_type(resp.content_type);
            *string charset = (resp.content_type =~ x/charset=["']?([^\s;,"']+)/i)[0];
            if (charset) {
                info.charset = charset;
            }
        }
        if (resp.redirects) {
            info.redirects = resp.redirects;
        }
        hash<auto> rv = {
            "code": code,
            "status_code": code,
            "status_message": status_message,
            "http_version": http_version,
            "protocol": resp.protocol,
            "headers": hdrs,
            "effective_url": resp.effective_url,
            "redirects": resp.redirects ?? (),
            "info": info,
            "request-headers": rf.getHeaders(),
        };
        if (exists resp.body) {
            rv."response-body" = resp.body;
            rv.info."response-body" = resp.body;
        }
        validateResponse(rv);
        return rv;
    }

    #! Returns the HTTP version for the given protocol
    private static string getHttpVersion(*string protocol) {
        if (protocol =~ /3/) {
            return "3";
        }
        if (protocol =~ /2/) {
            return "2";
        }
        return "1.1";
    }
}

#! Poll operation for non-blocking HTTP connection checks
/** Establishes a connection with an
    @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager" (HTTP/1.1, HTTP/2, or HTTP/3 as
    negotiated or configured) without sending a request.

    The goal is \c "connect", and the state is \c "connected" once the connection is ready; the output is then a
    hash with the \c url (the origin) and \c protocol keys.

    @since ConnectionProvider 3.1
*/
public class HttpConnectPollOperation inherits HttpClientIoPollOperation {
    #! Creates the poll operation for a connection check
    /** @param url the HTTP URL
        @param http_opts @ref HttpConnection options; see
        @ref HttpConnection::getAsyncConnectionManager() for the options used
        @param logger optional logger

        @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
    */
    constructor(string url, *hash<auto> http_opts, *Logger::LoggerInterface logger)
            : HttpClientIoPollOperation(HttpConnection::getAsyncConnectionManager(http_opts, logger, url), url,
                "GET",
                NOTHING, NOTHING, <HttpClientIoPollOptions>{
                    "goal": "connect",
                    "connect_only": True,
                    "max_connect_retries": 0,
                }, logger) {
        if (http_opts.connect_timeout) {
            # the option may be given as a relative date or as an integer number of milliseconds
            timeout timeout_ms = http_opts.connect_timeout;
            # on the monotonic clock (#6455)
            setDeadlineTimeout(timeout_ms);
        }
    }

    #! Returns the state: \c "connecting", \c "connected", or \c "aborted"
    string getState() {
        string state = HttpClientIoPollOperation::getState();
        return state == "completed" ? "connected" : state;
    }
}

#! Poll operation for non-blocking pings of plain HTTP connections through an HTTP proxy (qore#9757)
/** For a plain \c http:// target through an HTTP proxy, opening a TCP connection to the proxy alone never asks the
    proxy to authenticate or forward to the target.  When no \c ping_method is configured, this operation sends one
    \c HEAD request through the proxy without following redirects:
    - HTTP \c 407 (Proxy Authentication Required) fails and names the masked proxy URL
    - HTTP \c 502, \c 503, and \c 504 fail, noting that these status codes can also come from the target server
    - all other HTTP status codes succeed

    @since ConnectionProvider 3.19
*/
public class HttpProxyPingPollOperation inherits HttpClientIoPollOperation {
    private {
        #! The proxy URL (masked before appearing in any error message)
        string proxy_url;
        #! The error code raised for proxy ping failures
        string err_code;
    }

    #! Returns @ref True when a connect-only ping should probe the proxy with a single \c HEAD request
    static bool applies(string target_url, *string proxy) {
        return proxy.val() && (target_url =~ /^http:\/\//i);
    }

    #! Creates the poll operation using a new connection manager
    constructor(string base_url, *hash<auto> http_opts, *Logger::LoggerInterface logger,
            string err_code = "HTTP-PING-ERROR")
            : HttpClientIoPollOperation(HttpConnection::getAsyncConnectionManager(http_opts, logger, base_url),
                HttpClientIoPollOperation::getRequestParts(base_url, parse_url(base_url).path ?? "/").url,
                "HEAD", NOTHING, NOTHING,
                HttpProxyPingPollOperation::getProxyPingOptions(base_url, http_opts), logger) {
        self.proxy_url = http_opts.proxy ?? "";
        self.err_code = err_code;
    }

    #! Creates the poll operation using the given connection manager
    constructor(HttpClientIo::HttpClientConnectionManager mgr, string base_url, *hash<auto> http_opts,
            *Logger::LoggerInterface logger, string err_code = "HTTP-PING-ERROR")
            : HttpClientIoPollOperation(mgr,
                HttpClientIoPollOperation::getRequestParts(base_url, parse_url(base_url).path ?? "/").url,
                "HEAD", NOTHING, NOTHING,
                HttpProxyPingPollOperation::getProxyPingOptions(base_url, http_opts), logger) {
        self.proxy_url = http_opts.proxy ?? "";
        self.err_code = err_code;
    }

    #! Runs the plain-HTTP proxy ping synchronously using the given connection manager, closing it on exit
    static pingSync(HttpClientIo::HttpClientConnectionManager mgr, string base_url, *hash<auto> http_opts,
            *Logger::LoggerInterface logger, string err_code = "HTTP-PING-ERROR") {
        on_exit mgr.closeAll();
        HttpProxyPingPollOperation op(mgr, base_url, http_opts, logger, err_code);
        on_exit {
            if (!op.goalReached()) {
                op.abort();
            }
        }
        try {
            while (*hash<SocketPollInfo> info = op.continuePoll()) {
                Socket::poll((info,), 1s);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == err_code) {
                rethrow;
            }
            HttpClientIoPollOperation::rethrowError(ex);
        }
    }

    #! Runs the plain-HTTP proxy ping synchronously, closing its temporary connection manager on exit
    static pingSync(string base_url, *hash<auto> http_opts, *Logger::LoggerInterface logger,
            string err_code = "HTTP-PING-ERROR") {
        HttpProxyPingPollOperation::pingSync(HttpConnection::getAsyncConnectionManager(http_opts, logger, base_url),
            base_url, http_opts, logger, err_code);
    }

    private static hash<HttpClientIoPollOptions> getProxyPingOptions(string base_url, *hash<auto> http_opts) {
        hash<auto> req = HttpClientIoPollOperation::getRequestParts(base_url, parse_url(base_url).path ?? "/");
        hash<HttpClientIoPollOptions> rv = HttpClientIoPollOperation::getOptions("http-ping", http_opts, 0);
        rv.redirect_passthru = True;
        rv.max_redirects = 0;
        if (!rv.timeout_ms && http_opts.connect_timeout) {
            timeout ct = http_opts.connect_timeout;
            rv.timeout_ms = ct;
        }
        if (exists req.path) {
            rv.path = req.path;
        }
        return rv;
    }

    #! Fails on HTTP 407 and 502-504; all other HTTP status codes succeed
    private validateResponse(hash<auto> output) {
        int code = output.code;
        if (code == 407) {
            string masked_proxy = http_mask_url(get_masked_url(proxy_url));
            string msg = output.status_message.val() ? " " + http_mask_data(output.status_message) : "";
            throw err_code, sprintf("proxy %y returned HTTP 407%s", masked_proxy, msg), getMaskedErrorArg(output);
        }
        if (code >= 502 && code <= 504) {
            string masked_proxy = http_mask_url(get_masked_url(proxy_url));
            string msg = output.status_message.val() ? " " + http_mask_data(output.status_message) : "";
            throw err_code, sprintf("proxy %y returned HTTP %d%s (note: HTTP %d can also come from the target server)",
                masked_proxy, code, msg, code), getMaskedErrorArg(output);
        }
    }
}

#! Poll operation for async HTTP ping requests
/** Uses only non-blocking I/O for HTTP ping requests; the request is made with an
    @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager", so HTTP/1.1, HTTP/2, and HTTP/3 are
    supported as negotiated or as configured with the \c http_version option.

    The goal is \c "http-ping"; the output is the response as described for @ref HttpClientIoPollOperation; a
    response with a status code outside the range 200 - 299 raises an error with the error code given to the
    constructor.

    @since ConnectionProvider 2.2
*/
public class HttpPingPollOperation inherits HttpClientIoPollOperation {
    private {
        #! The error code for responses with a status code outside the range 200 - 299
        string err_code;
    }

    #! Creates the poll operation for an async HTTP ping
    /** @param base_url the HTTP URL
        @param method the HTTP method
        @param path the request path; a relative path is appended to any path in \a base_url, and an absolute URL is
        used as the request URL
        @param http_opts @ref HttpConnection options; see
        @ref HttpConnection::getAsyncConnectionManager() for the options used for the connection; the \c headers,
        \c username, \c password, \c max_redirects, \c redirect_passthru, \c timeout, and \c assume_encoding options
        are used for the request
        @param headers additional headers
        @param body the request body; ignored for \c GET requests
        @param logger optional logger
        @param err_code the error code for responses with a status code outside the range 200 - 299
        @param log_prefix the prefix of the log message logged when the ping is started

        @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
        @throw HTTP-CLIENT-BODY-ERROR the body is not a string or binary value

        @note Since ConnectionProvider 3.1 the request is made with \c HttpClientIo instead of
        @ref Qore::HTTPClient "HTTPClient"
    */
    constructor(string base_url, string method, string path, *hash<auto> http_opts, *hash<auto> headers, auto body,
            *Logger::LoggerInterface logger, string err_code = "HTTP-PING-ERROR",
            string log_prefix = "HttpConnection")
            : HttpClientIoPollOperation(HttpConnection::getAsyncConnectionManager(http_opts, logger, base_url),
                HttpClientIoPollOperation::getRequestParts(base_url, path ?? "/").url, method ?? "GET",
                HttpClientIoPollOperation::getRequestHeaders(base_url, http_opts, headers),
                HttpClientIoPollOperation::getRequestBody(method ?? "GET", body),
                HttpClientIoPollOperation::getTargetOptions(HttpClientIoPollOperation::getOptions("http-ping",
                    http_opts, 0), HttpClientIoPollOperation::getRequestParts(base_url, path ?? "/")), logger) {
        self.err_code = err_code;
        # the path is masked only if it is logged (qore#9192)
        if (logger && logger.isInfoEnabled()) {
            logger.logArgs("INFO", "%s async ping start: method=%s path=%y url=%y",
                (log_prefix, self.method, self.path ? http_mask_url(self.path) : self.path,
                http_mask_url(get_masked_url(base_url))));
        }
    }

    #! Raises an error if the status code of the response is not in the range 200 - 299
    private validateResponse(hash<auto> output) {
        if (output.code < 200 || output.code > 299) {
            throw err_code, sprintf("request failed with HTTP code %d (expected 200-299)", output.code),
                getMaskedErrorArg(output);
        }
    }
}

#! Poll operation for async HTTP requests
/** Uses non-blocking I/O for arbitrary HTTP requests, returning the full response; the request is made with an
    @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager", so HTTP/1.1, HTTP/2, and HTTP/3 are
    supported as negotiated or as configured with the \c http_version option.

    Unlike @ref HttpPingPollOperation which validates that the response is 2xx, this class
    returns the full response hash (code, headers, body) for any HTTP status code, allowing
    the caller to handle the response; see @ref HttpClientIoPollOperation for the output.

    The goal is \c "http-request".

    @since ConnectionProvider 3.0
*/
public class HttpRequestPollOperation inherits HttpClientIoPollOperation {
    #! Creates the poll operation for an async HTTP request
    /** @param base_url the HTTP URL
        @param method the HTTP method (GET, POST, etc.)
        @param path the request path; a relative path is appended to any path in \a base_url, and an absolute URL is
        used as the request URL
        @param body the request body; ignored for \c GET requests
        @param http_opts @ref HttpConnection options; see
        @ref HttpConnection::getAsyncConnectionManager() for the options used for the connection; the \c headers,
        \c username, \c password, \c max_redirects, \c redirect_passthru, \c timeout, and \c assume_encoding options
        are used for the request
        @param headers additional headers
        @param logger optional logger

        @throw HTTP-CLIENT-URL-ERROR the URL has no host or an unsupported scheme
        @throw HTTP-CLIENT-BODY-ERROR the body is not a string or binary value

        @note Since ConnectionProvider 3.1 the request is made with \c HttpClientIo instead of
        @ref Qore::HTTPClient "HTTPClient"
    */
    constructor(string base_url, string method, string path, auto body, *hash<auto> http_opts,
            *hash<auto> headers, *Logger::LoggerInterface logger)
            : HttpClientIoPollOperation(HttpConnection::getAsyncConnectionManager(http_opts, logger, base_url),
                HttpClientIoPollOperation::getRequestParts(base_url, path).url, method,
                HttpClientIoPollOperation::getRequestHeaders(base_url, http_opts, headers),
                HttpClientIoPollOperation::getRequestBody(method, body),
                HttpClientIoPollOperation::getTargetOptions(HttpClientIoPollOperation::getOptions("http-request",
                    http_opts), HttpClientIoPollOperation::getRequestParts(base_url, path)), logger) {
        # the path is masked only if it is logged (qore#9192)
        if (logger && logger.isInfoEnabled()) {
            logger.logArgs("INFO", "HttpRequest async start: method=%s path=%y url=%y",
                (self.method, self.path ? http_mask_url(self.path) : self.path,
                http_mask_url(get_masked_url(base_url))));
        }
    }
}

#! base class for HTTP-based connections that need their URLs rewritten to create the real connection object
/** Example of the usage is in \c RestConnection where the scheme \c rest:// is internally used as \c http://
*/
public class HttpBasedConnection inherits AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    #! Creates the connection object
    /** @param name the name of the connection
        @param desc connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes. See below
        @param options connection options
        @param logger optional logger interface for the connection

        See @ref ConnectionProvider::AbstractConnection::constructor() for \c attributes and \c options reference.

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    constructor(string name, string desc, string url, hash<auto> attributes, hash<auto> options,
            *LoggerInterface logger)
            : AbstractConnectionWithInfo(name, desc, url, attributes, options, logger) {
        # a CA file that holds a private key or no PEM certificate is refused here (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! Creates the connection object
    /** @param config with the following keys:
        - name (required string): the connection name
        - display_name (optional string): the display name
        - short_desc (optional string): a short description in plain text
        - desc (optional string): a long description with markdown formatting
        - url (required string): the connection URL
        - opts (optional hash): connection options
        - logger (optional LoggerInterface object): logger for the connection
        @param attr optional connection attributes
        - monitor (optional bool): should the connection be monitored? Default: True
        - enabled (optional bool): is the connection enabled? Default: True
        - locked (optional bool): is the connection locked? Default: False
        - debug_data (optional bool): debug data? Default: False
        - tags (optional hash): tags for the connection; no default value

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
    */
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # a CA file that holds a private key or no PEM certificate is refused here (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! returns @ref True, since this connection type supports the %Qore @ref Qore::Socket "Socket-based" polling API
    /** @return @ref True

        @since ConnectionProvider 1.7
    */
    bool supportsPollingApi() {
        return True;
    }

    #! Called to start the connection if the connection supports the polling API
    /** If the \c ping_method and \c ping_path options are set, an @ref HttpPingPollOperation is returned that sends
        a ping request with non-blocking I/O using \c HttpClientIo (supporting HTTP/1.1, HTTP/2, and HTTP/3).

        Otherwise the connection is checked by the \c startPollConnect() method of the object returned by
        @ref getPollImpl() (for example @ref Qore::HTTPClient::startPollConnect() "HTTPClient::startPollConnect()"),
        or, if the object has no such method, with an @ref HttpConnectPollOperation, which establishes a connection
        with \c HttpClientIo.

        @param logger an optional logger for the poll operation

        @return a socket poll operation object that will allow the connection goal to be reached with polling

        @see supportsPollingApi()

        @since ConnectionProvider 1.7

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see
        @ref ConnectionProvider::AbstractConnection::requireSandboxAccess()
        "AbstractConnection::requireSandboxAccess()"

        @note Before ConnectionProvider 3.1, connections whose client object has no \c startPollConnect() method
        raised an error here
    */
    Qore::AbstractPollOperation startPollConnect(*Logger::LoggerInterface logger) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            requireSandboxAccess(True);
        }
        # the module's code starts the poll operation, also with the client of a subclass, only for code that may use
        # the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        if (opts.ping_method && opts.ping_path) {
            try {
                return givePathErrors(new HttpPingPollOperation(getPingBaseUrl(), opts.ping_method, opts.ping_path,
                    getPingHttpOpts(), getPingHeaders(), getPingBody(opts.ping_method), logger));
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }
        if (!opts.ping_method && HttpProxyPingPollOperation::applies(getPingBaseUrl(), opts.proxy)) {
            string base_url = getPingBaseUrl();
            hash<auto> ping_opts = getPingHttpOpts();
            try {
                return givePathErrors(new HttpProxyPingPollOperation(getProxyPingConnectionManager(base_url,
                    ping_opts, logger), base_url, ping_opts, logger));
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }
        object client = getPollImpl();
        if (client.hasCallableMethod("startPollConnect")) {
            # the synchronous client connects outside get() and getAsync(): code restricted from NETWORK may connect
            # only to the target of a connection that was lent to it (qore#7262), checked before connecting
            if (client.hasCallableMethod("getURL")) {
                # the target only (scheme, host and port) of a builtin client: its credentials and path, which the
                # calling code can set, are not given to the check (qore#7236)
                if (client instanceof Qore::HTTPClient) {
                    checkLentNetworkTarget(cast<Qore::HTTPClient>(client).getURL(UC_TARGET),
                        cast<Qore::HTTPClient>(client).getProxyURL(UC_TARGET));
                } else {
                    checkLentNetworkTarget(client.getURL(), client.hasCallableMethod("getProxyURL")
                        ? client.getProxyURL() : NOTHING);
                }
            } else if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
                throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the NETWORK "
                    "functional domain, and the target of the connection's client cannot be checked", name);
            }
            try {
                return client.startPollConnect();
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }
        # the connection's client object does not support the polling API
        try {
            return givePathErrors(new HttpConnectPollOperation(getPingBaseUrl(), getPingHttpOpts(), logger));
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Returns @ref True if this connection's synchronous @ref ping() performs only a connect-only check (qore#9757)
    /** Subclasses whose @ref getImpl() only opens a connection (or creates a lazy client without doing real
        initialization such as loading a WSDL) return @ref True so that a plain \c http:// connection through an HTTP
        proxy probes the proxy with a single \c HEAD request on synchronous @ref ping() as well.
    */
    private bool usesConnectOnlyPing() {
        return False;
    }

    #! Performs the internal ping
    /** For a connect-only plain \c http:// target through an HTTP proxy without \c ping_method, sends one \c HEAD
        request through the proxy (see @ref HttpProxyPingPollOperation); otherwise calls @ref get().
    */
    private pingImpl() {
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        if (usesConnectOnlyPing() && !opts.ping_method
                && HttpProxyPingPollOperation::applies(getPingBaseUrl(), opts.proxy)) {
            string base_url = getPingBaseUrl();
            hash<auto> ping_opts = getPingHttpOpts();
            HttpProxyPingPollOperation::pingSync(getProxyPingConnectionManager(base_url, ping_opts, logger), base_url,
                ping_opts, logger);
            return;
        }
        AbstractConnectionWithInfo::pingImpl();
    }

    #! Returns @ref True since HTTP-based connections support the async request API
    /** @return @ref True

        @since ConnectionProvider 3.0
    */
    bool supportsAsyncRequestApi() {
        return True;
    }

    #! Starts a non-blocking HTTP request on the connection
    /** @param method the HTTP method (GET, POST, PUT, DELETE, PATCH, etc.)
        @param path the request path
        @param body the request body
        @param headers optional request headers
        @param logger an optional logger interface

        @return a poll operation for the async request

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see
        @ref ConnectionProvider::AbstractConnection::requireSandboxAccess()
        "AbstractConnection::requireSandboxAccess()"

        @since ConnectionProvider 3.0
    */
    Qore::AbstractPollOperation startPollRequest(string method, string path, auto body,
            *hash<auto> headers, *Logger::LoggerInterface logger) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            requireSandboxAccess(True);
        }
        # the module's code starts the request only for code that may use the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        try {
            return givePathErrors(new HttpRequestPollOperation(real_url, method, path, body, getPingHttpOpts(),
                getPingHeaders() + headers, logger));
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Returns True if the client that get() creates is bound to the connection's creator (qore#7262)
    /** A client that creates its connections with the connection manager of HttpClientIo takes the creator's proof
        (see @ref HttpClientIo::HttpClientCreatorProof "HttpClientCreatorProof"), and a builtin client that the class
        checks before it connects cannot be used by code restricted from the \c NETWORK domain; a synchronous client
        of Qore code (a subclass of @ref Qore::HTTPClient "HTTPClient" such as @ref RestClient::RestClient
        "RestClient") makes its requests for any caller from targets that the caller can change, so it is not given to
        restricted code (see checkLentClientTarget()).  This implementation returns False.

        @since %ConnectionProvider 3.1
    */
    private bool hasBoundClient() {
        return False;
    }

    #! Returns @ref True: the synchronous client reads its CA certificates when it is created
    /** This is so for every client based on @ref Qore::HTTPClient "HTTPClient".  A connection class whose synchronous
        client is an asynchronous one, which reads them when it connects, returns @ref False

        @since %ConnectionProvider 3.26
    */
    private bool syncClientNeedsFileAccess() {
        return True;
    }

    #! Returns client options with the CA certificate options converted for the client (qore#8969)
    /** The \c ssl_ca_cert_data option, and an \c ssl_ca_file option that is a location with a scheme, which a
        client does not read by itself, are given to the client as an \c ssl_trust_store option (see
        @ref HttpClientIo::http_client_ca_trust_options() "http_client_ca_trust_options()"); a connection that creates
        a client from its \c real_opts without the HttpClientIo module's own processing of the TLS client options (a
        synchronous client that is an \c HTTPClient) gives it the options with this method

        A class that overrides this method must return the certificates of the given options: clients with the same CA
        certificate options can share a login (since %ConnectionProvider 3.41)

        @param client_opts the options of the connection's client
        @param only_tls if the client needs the certificates only for a TLS connection (since %ConnectionProvider 3.41)

        @return the options of the client

        @throw CONNECTION-OPTION-ERROR the CA certificate options are invalid or cannot be read; see
        @ref HttpClientIo::http_client_ca_trust_store() "http_client_ca_trust_store()"

        @since ConnectionProvider 3.5
    */
    private hash<auto> getCaTrustClientOptions(hash<auto> client_opts, bool only_tls = False) {
        # also outside of get() and getAsync(), such as for the settings of a token signer: the certificates are read,
        # but the options get no value of a reference that the host permitted
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        return HttpClientIo::http_client_ca_trust_options(client_opts, "CONNECTION-OPTION-ERROR", only_tls);
    }

    #! Returns \c real_opts: the copy of the options that the clients of HTTP-based connections are created from
    /** For code restricted from the \c FILESYSTEM or \c NETWORK domain that is lent the connection, its file and
        location options are those that the connection's creator gave (qore#7327)
    */
    private *list<string> getLentOptionMembersImpl() {
        return ("real_opts",);
    }

    #! Returns @ref True: the clients of the connection are bound to its creator's target by its creator proof
    /** Restricted code that was lent the connection may change its members within that target (see
        checkLentClientTarget()), so AbstractConnection::checkLentTarget() does not confine it to the members that
        the connection's creator set (qore#7327)
    */
    private bool hasCreatorBoundClients() {
        return True;
    }

    #! Checks the client that get() or getPollImpl() creates for code restricted from NETWORK (qore#7262)
    /** A connection whose client is not bound to its creator (see hasBoundClient()) gives no synchronous client to
        restricted code (its async client is bound, if it is, see @ref sandbox_lent_connections); otherwise the
        connection's real URL and the real URL of its
        \c url member, which restricted code that was lent the connection can change, must be the target that the
        connection's creator gave, and its \c proxy option its proxy

        @throw PERMISSION-DENIED the client is not bound to the creator, or the target or the proxy is not the one that
        the connection's creator gave
    */
    private checkLentClientTarget() {
        if (!hasBoundClient()) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the NETWORK "
                "functional domain, and the connection's synchronous client is not bound to the target of the code "
                "that created the connection", name);
        }
        # the configured URLs and proxy are checked by their targets only (scheme, host and port, without user
        # information), as the client parses them (qore#7236)
        *string proxy = opts.proxy.val() ? getLentTargetUrl(opts.proxy) : NOTHING;
        checkLentNetworkTarget(getLentTargetUrl(real_url ?? url), proxy);
        if (url.val() && url != real_url) {
            checkLentNetworkTarget(getLentTargetUrl(getRealUrl(url, getConnectionSchemeInfo(), getType())), proxy);
        }
    }

    #! Checks the target and the proxy that the connection's async client is created for for a restricted borrower (qore#7862)
    /** @throw PERMISSION-DENIED the target or the proxy is not the one that the connection's creator gave
    */
    private checkLentAsyncTarget() {
        # the configured URLs and proxy are checked by their targets only (scheme, host and port, without user
        # information), as the client parses them (qore#7236)
        *string proxy = opts.proxy.val() ? getLentTargetUrl(opts.proxy) : NOTHING;
        checkBorrowerTarget(getLentTargetUrl(real_url ?? url), proxy);
        if (url.val() && url != real_url) {
            checkBorrowerTarget(getLentTargetUrl(getRealUrl(url, getConnectionSchemeInfo(), getType())), proxy);
        }
    }

    #! Called by the constructor to set the real URL
    /** @param url the new URL

        sets the real HTTP URL for HTTP-based connections
    */
    private setRealUrl(*string url) {
        if (exists url) {
            real_url = getRealUrl(url, getConnectionSchemeInfo(), getType());
        }
    }

    #! Returns the base URL for ping operations
    private string getPingBaseUrl() {
        return real_url;
    }

    #! Returns HTTP options for ping operations
    private hash<auto> getPingHttpOpts() {
        return limitClientOptions(bindEnvReferences(opts){keys HttpConnection::ConnectionScheme.options}
            + {"url": getPingBaseUrl()}, True);
    }

    #! Returns HTTP headers for ping operations
    private hash<auto> getPingHeaders() {
        hash<auto> headers;
        headers += opts.headers;
        headers += opts.ping_headers;
        return headers;
    }

    #! Returns the ping body based on the HTTP method
    private auto getPingBody(string method) {
        return method == "GET" ? NOTHING : opts.ping_body;
    }
}
} # ConnectionProvider namespace
