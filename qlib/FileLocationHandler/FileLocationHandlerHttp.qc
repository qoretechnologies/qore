# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerHttp.qc module for returning file data from a URL-like location string

/*  FileLocationHandlerHttp Copyright 2021 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FileLocationHandler module
public namespace FileLocationHandler {
#! The class for handling http(s):// locations
/** Requests are made with the \c HttpClientIo module, which supports HTTP/1.1, HTTP/2, and HTTP/3; see
    @ref filelocationhandler_http.

    A handler normally makes each request from the location URL.  It can instead be bound to an
    already-configured client, in which case the location is a URI path on that client's target rather than a URL;
    this is how a connection provides a native file location handler without reimplementing the transport.

    @see @ref FileLocationHandler::FileLocationHandler::getHttpHandlerForClient() "FileLocationHandler::getHttpHandlerForClient()"
*/
class FileLocationHandlerHttp inherits AbstractFileLocationHandler {
    private {
        #! The client this handler was bound to, if any
        /** A @ref Qore::HTTPClient "HTTPClient", whose configuration is used for requests, or an
            \c HttpClientIo::HttpClientConnectionManager used for requests
        */
        *object bound_client;

        #! True if code restricted from the network bound the handler to its client (qore#6959)
        bool bound_by_restricted;

        #! The connection manager of a bound handler
        *object bound_mgr;

        #! The request settings of a bound handler
        *hash<HttpIoRequestInfo> bound_info;
    }

    #! Creates a handler that makes each request from the location URL
    constructor() {
    }

    #! Creates a handler bound to an already-configured client
    /** @param client the client to use for every request: a @ref Qore::HTTPClient "HTTPClient" (or a subclass),
        whose configuration is used to make requests with a new \c HttpClientIo::HttpClientConnectionManager, or an
        \c HttpClientIo::HttpClientConnectionManager, in which case \a url is required
        @param url the target URL for requests made with a connection manager; any user information is sent with
        HTTP basic authentication, and any path is ignored, as locations are URI paths
        @param opts request options for a connection manager: \c headers (default request headers),
        \c error_passthru, \c redirect_passthru, \c max_redirects (at most the manager's own \c max_redirects
        option, which bounds every request of the manager), \c timeout (in milliseconds), and \c encoding_passthru

        @throw LOCATION-ERROR \a client is neither an \c HTTPClient nor a connection manager, or no URL was given
        for a connection manager; \c error_passthru, \c redirect_passthru or \c encoding_passthru is
        not a boolean value (see @ref filelocationhandler_bool_options)

        @note When bound, the location is a URI path on the client's target rather than a URL, and the handler
        neither changes nor closes the client
    */
    constructor(object client, *string url, *hash<auto> opts) {
        # the handler is not a capability of the host if code restricted from the network bound it (qore#6959)
        bound_by_restricted = SandboxManager::isLentToRestricted(DOM_NETWORK);
        bound_client = client;
        if (client instanceof HTTPClient) {
            HTTPClient hc = cast<HTTPClient>(client);
            hash<auto> config = hc.getHttpConfig();
            # the pinned certificate of the client, if any, takes precedence over ssl_verify_cert (qore#8723)
            hash<auto> mgr_opts = config{"http_version", "ssl_verify_cert", "ssl_pinned_cert", "ssl_cert_data",
                "ssl_key_data", "ssl_key_password", "max_response_body_size", "sensitive_headers"} + {
                "timeout": hc.getTimeout(),
                "connect_timeout": hc.getConnectTimeout(),
                "proxy": hc.getProxyURL(),
            };
            # the server is verified against the CA certificates of the client, if it has any; they come from the
            # client itself: the calling code can have borrowed it without a right to read the CA files, and the
            # configuration is that of a class of the calling code if it overrides getHttpConfig().
            # As the client does, the handler reads them only if the server's certificate is verified against them
            if (!config.ssl_pinned_cert
                && (config.ssl_verify_cert ?? (get_global_tls_verify_mode() == TlsVerifyMode::Strict))) {
                try {
                    if (*SSLTrustStore store = HTTPClient::getCaTrustStore(hc)) {
                        mgr_opts.ssl_trust_store = store;
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "SSLTRUSTSTORE-ERROR" || (config.url ?? hc.getURL()) !~ /^http:/i) {
                        rethrow;
                    }
                    # requests to an http:// URL need no certificates; a redirect to a TLS server is refused, as with
                    # the client
                    mgr_opts.ssl_trust_store = SSLTrustStore::getEmpty();
                }
            }
            # TLS credentials supplied as objects at construction are omitted from getHttpConfig(); pass the
            # objects and their permitted origins directly to the connection manager (qore#10361)
            if (*hash<auto> tls_creds = HTTPClient::getOriginTlsCredentials(hc)) {
                if (!tls_creds.origins) {
                    throw "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR",
                        "TLS client credentials are restricted to the configured origins";
                }
                mgr_opts.origin_tls_credentials = {
                    "url": tls_creds.origins[0],
                    "additional_origins": tls_creds.origins.size() > 1 ? tls_creds.origins[1..] : NOTHING,
                    "cert": tls_creds.cert,
                    "key": tls_creds.key,
                };
            }
            bound_mgr = HttpIoSupport::createManager(mgr_opts);
            bound_info = HttpIoSupport::getRequestInfo(config.url ?? hc.getURL(), <HttpIoRequestInfo>{
                "headers": config.headers ?? {},
                "error_passthru": hc.getErrorPassthru(),
                "redirect_passthru": hc.getRedirectPassthru(),
                "encoding_passthru": hc.getEncodingPassthru(),
                "assume_encoding": hc.getAssumedEncoding(),
                "max_redirects": hc.getMaxRedirects(),
                "timeout": hc.getTimeout(),
            }, config.username, config.password);
            return;
        }
        if (!url.val() || !HttpIoSupport::isConnectionManager(client)) {
            throw "LOCATION-ERROR", sprintf("cannot bind an HTTP location handler to an object of class %y; "
                "expecting an HTTPClient, or an HttpClientIo::HttpClientConnectionManager with a URL",
                client.className());
        }
        if (*hash<auto> unknown = opts - (keys BoundManagerOpts)) {
            # the keys are written with location_error_text(): a key that is not valid in its encoding cannot be
            # written (qore#9006)
            throw "LOCATION-ERROR", sprintf("unsupported request option(s) %s; supported options: %y",
                location_error_text(keys unknown), keys BoundManagerOpts);
        }
        bound_mgr = client;
        hash<UrlInfo> url_info = parse_url(url);
        # the user information of a URL is percent-decoded (RFC 3986 section 3.2.1; qore#9200)
        # the bool request options are read only as boolean values, as the options of a location (qore#8909)
        bound_info = HttpIoSupport::getRequestInfo(url, <HttpIoRequestInfo>{
            "headers": opts.headers ?? {},
            "error_passthru": exists opts.error_passthru
                && location_bool_option(url, "error_passthru", opts.error_passthru),
            "redirect_passthru": exists opts.redirect_passthru
                && location_bool_option(url, "redirect_passthru", opts.redirect_passthru),
            "encoding_passthru": exists opts.encoding_passthru
                && location_bool_option(url, "encoding_passthru", opts.encoding_passthru),
            "max_redirects": opts.max_redirects ?? HttpIoSupport::DefaultMaxRedirects,
            "timeout": opts.timeout ?? client.getRequestTimeout(),
        }, decode_url_userinfo(url_info.username), decode_url_userinfo(url_info.password, True));
    }

    #! Returns @ref True if this handler is bound to an already-configured client
    private bool isBoundImpl() {
        return exists bound_client;
    }

    public {
        #! Valid HTTP location options
        /** @see @ref filelocationhandler_http
        */
        const HttpClientLocationOpts = {
            "connect_timeout": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "connection timeout in milliseconds",
            },
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the string encoding for any strings returned or sent",
            },
            "encoding_passthru": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "do not decode known content-encodings but rather pass the body through as-is",
            },
            "error_passthru": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "HTTP status codes indicating errors will not cause an `HTTP-CLIENT-RECEIVE-ERROR` exception "
                    "to be raised",
            },
            "http_version": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The HTTP version to use: `auto` (the default), `1.0` or `1.1` (HTTP/1.1), `2.0`, or `3.0`",
            },
            "max_response_body_size": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "the maximum size in bytes of a response body received into memory, as received and after "
                    "its content encoding is decoded; 0 means no limit (since FileLocationHandler 3.0)",
            },
            "method": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the HTTP method to use; if not given then `GET` is used for reads, and `POST` is used for "
                    "writes",
            },
            "proxy": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The proxy URL for connecting through a proxy",
                "sensitive": True,
            },
            "redirect_passthru": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "redirect responses will be passed to the caller instead of followed",
            },
            "ssl_cert_data": <FileHandlerOptionInfo>{
                "type": "data",
                "desc": "the X.509 certificate data in PEM format (string) or in DER format (binary); if this "
                    "option is set, then `ssl_cert_path` is ignored",
            },
            "ssl_cert_path": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "a path to an X.509 client certificate file in PEM format; if this option is used, then the "
                    "calling context must not be restricted with sandbox restriction `PO_NO_FILESYSTEM` which is "
                    "checked at runtime",
            },
            "ssl_key_data": <FileHandlerOptionInfo>{
                "type": "data",
                "sensitive": True,
                "desc": "the X.509 private key data in PEM format (string) or in DER format (binary); if this "
                    "option is set, then `ssl_key_path` is ignored",
            },
            "ssl_key_path": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "a path to a private key file in PEM format; if this option is used, then the "
                    "calling context must not be restricted with sandbox restriction `PO_NO_FILESYSTEM` which is "
                    "checked at runtime",
            },
            "ssl_key_password": <FileHandlerOptionInfo>{
                "type": "string",
                "sensitive": True,
                "desc": "the password to the private key given with `ssl_key_path`",
            },
            "ssl_pinned_cert": <FileHandlerOptionInfo>{
                "type": "data",
                "desc": "the X.509 certificate pinned for the server in PEM format (string) or in DER format "
                    "(binary); if set, the server is accepted if and only if its certificate is this certificate, "
                    "without verifying the certificate chain and the host name; the pin takes precedence over "
                    "`ssl_verify_cert`",
            },
            "ssl_verify_cert": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "the server's certificate will only be accepted if it's verified",
            },
            "timeout": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "I/O timeout in milliseconds",
            },
        };

        #! Location options supported when the handler is bound to a client
        /** Every other option in @ref HttpClientLocationOpts configures the construction of a client, which a
            bound handler does not do; accepting one would silently ignore it
        */
        const BoundLocationOpts = {
            "encoding": HttpClientLocationOpts.encoding,
            "headers": <FileHandlerOptionInfo>{
                "type": "hash",
                "desc": "an optional hash of headers to send with the request",
                "sensitive_entries_rule": "http-headers",
            },
            "method": HttpClientLocationOpts.method,
        };

        #! Request options accepted when binding a handler to an \c HttpClientIo::HttpClientConnectionManager
        /** @since FileLocationHandler 3.0
        */
        const BoundManagerOpts = {
            "encoding_passthru": True,
            "error_passthru": True,
            "headers": True,
            "max_redirects": True,
            "redirect_passthru": True,
            "timeout": True,
        };
    }

    #! The network for the code that calls it, unless the handler is bound to a client that it was given (qore#6959)
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        # a client that restricted code bound is not a capability of the host; the certificate and key files are
        # local files that the handler reads for the caller (qore#6959)
        return ((isBoundImpl() && !bound_by_restricted) ? 0 : DOM_NETWORK)
            | AbstractFileLocationHandler::getOptionCallerDomains(opts);
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the string of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an HTTP call
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        # the text is decoded without a check, which the encoding_errors option makes below; the rule of the HTTP
        # clients for a response body would give text that is not valid in its encoding in ISO-8859-1 (qore#6604)
        return getResponseText(scheme, location, opts, request(scheme, location, opts, "GET", NOTHING, False));
    }

    #! Retrieves a text file and the way that it came from the given location
    /** The text is that of @ref getTextFileImpl(); the result includes the effective URL and the redirects followed

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the text and the way that it came

        @note This method can throw any exception related to making an HTTP call

        @since FileLocationHandler 3.11
    */
    private hash<FileTextResult> getTextResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> resp = request(scheme, location, opts, "GET", NOTHING, False);
        return FileLocationHandlerHttp::getIoTextResult(getResponseText(scheme, location, opts, resp),
            getResourceRequestedLocation(scheme, location), resp);
    }

    #! Returns the result of a read of text
    /** @param text the text
        @param requested_location the location requested, or @ref nothing for the URL of the first request made
        @param resp the response that the text came with

        @since FileLocationHandler 3.11
    */
    static hash<FileTextResult> getIoTextResult(string text, *string requested_location, hash<auto> resp) {
        return <FileTextResult>{
            "text": text,
            # the request URLs never have user information
            "requested_location": requested_location ?? resp.redirects[0].request_url ?? resp.effective_url,
            "effective_location": resp.effective_url,
            "redirects": FileLocationHandlerHttp::getRedirects(resp.redirects),
        };
    }

    #! Returns the text of a response whose body was not decoded to a string
    private string getResponseText(string scheme, string location, *hash<auto> opts, hash<auto> resp) {
        # the request's assumed encoding: the encoding option, or the one of a bound client
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, "GET", NOTHING);
        string assumed = info.assume_encoding;
        # a body with a content coding that was not decoded (the encoding_passthru option) is not text
        bool content_encoded = info.encoding_passthru && resp.body.typeCode() == NT_BINARY
            && call_static_method("HttpClientIo::HttpClientStreamHandle", "getContentCoding",
                resp.headers."content-encoding");
        if (!content_encoded) {
            # the HttpClientIo module is loaded when the request is made
            resp = call_static_method("HttpClientIo::HttpClientStreamHandle", "decodeResponseText", resp, assumed,
                "keep");
        }
        string text = HttpIoSupport::getStringBody(resp, assumed);
        return AbstractFileLocationHandler::checkTextEncoding(text, opts.encoding_errors,
            AbstractFileLocationHandler::getRequestedLocation(scheme, location));
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an HTTP call
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        # the data of a binary file are the octets received
        hash<auto> resp = request(scheme, location, opts, "GET", NOTHING, False);
        return FileResourcePollOperation::getBinaryOutput(resp.body);
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** The poller's output is the response body: the octets received, after any content encoding is decoded; a
        text body is not converted, so any byte order mark is kept.  Error responses are returned like any other
        response

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data
    */
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, "GET");
        info.decode_text = False;
        return new HttpIoBodyPollOperation(new HttpIoRequestPollOperation(getManager(info), info));
    }

    #! Retrieves a resource and its metadata from the given location
    /** The data is the octets of the response body after any content encoding is decoded: a text body is not
        converted, so any byte order mark is kept, and its content type in the information tells how to decode it;
        the information includes the effective URL,
        the final response headers, and the redirects followed.  An HTTP error status raises the same
        \c HTTP-CLIENT-RECEIVE-ERROR exception as the other read methods, unless the \c error_passthru option (or
        the bound client's setting) is enabled.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the resource's data and metadata

        @note This method can throw any exception related to making an HTTP call

        @since FileLocationHandler 3.0
    */
    private hash<FileResourceResult> getResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> resp = request(scheme, location, opts, getReadMethod(opts), NOTHING, False);
        return FileLocationHandlerHttp::getIoResourceResult(getResourceRequestedLocation(scheme, location), resp);
    }

    #! Retrieves an I/O poller to retrieve a resource and its metadata from the given location
    /** The poller follows redirects and reports the same result and errors as @ref getResourceImpl() without
        blocking; see @ref filelocationhandler_resources

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, getReadMethod(opts));
        info.decode_text = False;
        *string requested_location = getResourceRequestedLocation(scheme, location);
        bool error_passthru = info.error_passthru;
        return new FileResourcePollOperation(new HttpIoRequestPollOperation(getManager(info), info),
            hash<FileResourceResult> sub (auto output) {
                if (!error_passthru) {
                    HttpIoSupport::checkResponse(output);
                }
                return FileLocationHandlerHttp::getIoResourceResult(requested_location, output);
            });
    }

    #! Returns a resource result from the response of a request made with \c HttpClientIo
    /** @param requested_location the requested location, or @ref nothing to report the URL of the first request
        made, as for a handler bound to a client, whose locations are paths that the client resolves
        @param resp the response: \c status_code, \c headers, \c headers_raw, \c body, \c effective_url, and
        \c redirects

        @return the resource result

        @since FileLocationHandler 3.0
    */
    static hash<FileResourceResult> getIoResourceResult(*string requested_location, hash<auto> resp) {
        hash<FileResourceInfo> rinfo = <FileResourceInfo>{
            # the request URLs never have user information
            "requested_location": requested_location ?? resp.redirects[0].request_url ?? resp.effective_url,
            "effective_location": resp.effective_url,
            "http": <HttpFileResourceInfo>{
                "status_code": resp.status_code,
                "headers": AbstractFileLocationHandler::getHeaderValues(resp.headers_raw ?? resp.headers),
                "redirects": FileLocationHandlerHttp::getRedirects(resp.redirects),
            },
        };
        AbstractFileLocationHandler::setContentType(\rinfo, rinfo.http.headers."content-type"[0]);
        return <FileResourceResult>{
            "data": FileResourcePollOperation::getBinaryOutput(resp.body),
            "info": rinfo,
        };
    }

    #! Returns the redirects followed from the redirect information of an HTTP request
    /** @param redirects the \c redirects key of an @ref HttpIoRequestPollOperation output hash

        @return the redirects followed with normalized headers

        @since FileLocationHandler 3.0
    */
    static list<hash<HttpFileRedirectInfo>> getRedirects(*list<auto> redirects) {
        list<hash<HttpFileRedirectInfo>> rv = ();
        foreach hash<auto> redirect in (redirects) {
            rv += <HttpFileRedirectInfo>{
                "request_url": redirect.request_url,
                "status_code": redirect.status_code,
                "location": redirect.location,
                "target_url": redirect.target_url,
                "headers": AbstractFileLocationHandler::getHeaderValues(redirect.headers),
            };
        }
        return rv;
    }

    #! Returns the requested location of a resource, or @ref nothing for a bound handler
    /** For a bound handler the location is a path that the client resolves against its own URL, so the requested
        location is the URL of the first request made; see @ref getIoResourceResult()
    */
    private *string getResourceRequestedLocation(string scheme, string location) {
        return bound_client ? NOTHING : AbstractFileLocationHandler::getRequestedLocation(scheme, location);
    }

    #! Returns the read method
    private static string getReadMethod(*hash<auto> opts) {
        return opts.method ? opts.method.upr() : "GET";
    }

    #! Returns a stream reader for the file's data at the given location
    /** The response headers are received before this method returns, so an error response or a failed
        connection is raised here; the body is read from the network as the stream is read.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an HTTP call
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> response = getBinaryStreamIntern(scheme, location, opts);
        Qore::InputStream stream = response.stream;
        if (!response.decoded) {
            # the octets of a body that is not decoded are not text
            return new StreamReader(stream, opts.encoding, opts.encoding_errors);
        }

        return FileLocationHandlerHttp::getTextStreamReader(stream, response.headers,
            opts.encoding ?? HttpIoSupport::DefaultAssumedEncoding, opts.encoding, opts.encoding_errors);
    }

    #! Returns a stream reader for the text of a decoded response body
    /** The encoding of the text is determined by the rules shared by all HTTP clients (see
        @ref Qore::get_http_body_encoding() "get_http_body_encoding()") from the headers and the start of the body

        @param stream the stream of the body
        @param headers the headers of the response with lower-case names
        @param assumed the encoding assumed for text whose encoding is not determined otherwise
        @param encoding the encoding of a body that is not text
        @param encoding_errors the \c encoding_errors option

        @return a stream reader for the text without its byte order mark, if any

        @since FileLocationHandler 3.25
    */
    static Qore::StreamReader getTextStreamReader(Qore::InputStream stream, *hash<auto> headers, string assumed,
            *string encoding, *string encoding_errors) {
        binary start;
        while (start.size() < HttpIoSupport::EncodingSniffSize) {
            *binary b = stream.read(HttpIoSupport::EncodingSniffSize - start.size());
            if (!b) {
                break;
            }
            start += b;
        }
        *string content_type = HttpIoSupport::getHeaderValue(headers."content-type");
        *string enc = get_http_body_encoding(content_type, start, assumed);
        if (enc && start) {
            # a byte order mark is not part of the text: the decoded start of the body is shorter by its size
            # only the size of the byte order mark is taken from it: the start of the body can end inside a
            # character, so its text is not checked here (the StreamReader checks the text that it reads)
            data decoded = decode_http_body(content_type, start, assumed, "keep");
            int bom_len = start.size() - decoded.size();
            if (bom_len) {
                start = start.substr(bom_len);
            }
        }
        if (start) {
            stream = new HttpIoPrefixInputStream(start, stream);
        }
        # a body that is not text is read in the encoding option, as before
        return new StreamReader(stream, enc ?? encoding, encoding_errors);
    }

    #! Retrieves a binary file from the given location
    /** The response headers are received before this method returns, so an error response or a failed
        connection is raised here; the body is read from the network as the stream is read, and any content
        encoding is decoded as it is read unless the \c encoding_passthru option is set.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved

        @throw ENCODING-ERROR the response's \c Content-Encoding header names an unsupported or malformed coding, or
        stacks more than 5 codings (unless \c encoding_passthru is set)

        @note This method can throw any exception related to making an HTTP call
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        return getBinaryStreamIntern(scheme, location, opts).stream;
    }

    #! Retrieves a file from the given location as a stream
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a hash with the following keys:
        - \c stream: an input stream of the file's contents
        - \c headers: the response headers
        - \c decoded: @ref True if the stream delivers the decoded body (not a body with a content encoding that
          is passed through)
    */
    private hash<auto> getBinaryStreamIntern(string scheme, string location, *hash<auto> opts) {
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, "GET");
        object mgr = getManager(info);
        HttpIoRequestPollOperation op(mgr, info, True);
        hash<auto> resp;
        try {
            resp = HttpIoSupport::runSync(op, info.timeout);
            if (!info.error_passthru && (resp.status_code < 100 || resp.status_code >= 300)) {
                # the error body is read to be reported in the exception
                HttpIoInputStream error_stream(resp.stream, resp.initial_body, resp.complete, info.timeout);
                binary body;
                while (*binary b = error_stream.read(HttpIoSupport::MaxErrorBodySize - body.size())) {
                    body += b;
                    if (body.size() >= HttpIoSupport::MaxErrorBodySize) {
                        break;
                    }
                }
                HttpIoSupport::checkResponse(resp + {"body": body});
            }
        } catch (hash<ExceptionInfo> ex) {
            if (resp.stream) {
                try {
                    resp.stream.cancel();
                } catch () {
                    # ignore cleanup errors so the original exception and remaining cleanup are not masked
                }
            }
            op.abort();
            if (!bound_mgr) {
                mgr.closeAll();
            }
            rethrow;
        }
        list<string> codings;
        try {
            codings = HttpIoSupport::getContentCodings(resp.headers."content-encoding", info.encoding_passthru);
        } catch (hash<ExceptionInfo> ex) {
            if (resp.stream) {
                try {
                    resp.stream.cancel();
                } catch () {
                    # ignore cleanup errors so the original exception and remaining cleanup are not masked
                }
            }
            op.abort();
            if (!bound_mgr) {
                mgr.closeAll();
            }
            rethrow;
        }
        Qore::InputStream rv = new HttpIoInputStream(resp.stream, resp.initial_body, resp.complete, info.timeout,
            bound_mgr ? NOTHING : mgr);
        if (codings && !info.encoding_passthru) {
            # RFC 9110 section 8.4: wrap decompressors in reverse order (innermost stream decodes the outer coding)
            for (int i = codings.size() - 1; i >= 0; --i) {
                rv = new TransformInputStream(rv, get_decompressor(HttpIoSupport::CodingAlgorithms{codings[i]}));
            }
        }
        return {
            "stream": rv,
            "headers": resp.headers,
            "decoded": !codings || !info.encoding_passthru,
        };
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @note This method can throw any exception related to making an HTTP call
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        if (opts.encoding && contents.typeCode() == NT_STRING) {
            contents = convert_encoding(contents, opts.encoding);
        }
        request(scheme, location, opts, "POST", contents);
    }

    #! Returns an output stream for writing data to the given location
    /** The data written is sent with chunked transfer encoding (HTTP/1.1) or as the request body stream (HTTP/2
        and HTTP/3) as it is written; the request is started when this method returns, and the response is
        received once the stream is closed

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object is written in the background; to ensure that the data has
          been written to the target, call OutputStreamWrapper::waitForIo(), which also raises any error, including
          \c HTTP-CLIENT-RECEIVE-ERROR for an error response unless the \c error_passthru option is set
        - This method can throw any exception related to making an HTTP call
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, "POST");
        object mgr = getManager(info);
        bool own_mgr = !bound_mgr;
        hash<auto> hdr = info.headers;
        if (!HttpIoSupport::hasHeader(hdr, "content-type")) {
            hdr."Content-Type" = "application/octet-stream";
        }
        object stream;
        try {
            stream = mgr.acquireAndStartStreaming(info.origin, info.method, info.path, hdr, True);
        } catch (hash<ExceptionInfo> ex) {
            if (own_mgr) {
                mgr.closeAll();
            }
            HttpIoSupport::rethrowError(ex);
        }

        # the thread that ends the request may fail to start
        on_error {
            stream.cancel();
            if (own_mgr) {
                mgr.closeAll();
            }
        }

        # run the I/O operation in the background
        return OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            on_exit {
                if (own_mgr) {
                    mgr.closeAll();
                }
            }
            try {
                # an exception is raised instead of the end of the data if the output stream is cancelled (qore#9760)
                while (*binary chunk = is.read(HttpIoSupport::StreamChunkSize)) {
                    stream.sendData(chunk);
                }
                stream.sendData(binary(), True);
                # read the response
                HttpIoInputStream response_stream(stream, (), False, info.timeout);
                binary body;
                while (*binary b = response_stream.read(HttpIoSupport::MaxErrorBodySize)) {
                    if (body.size() < HttpIoSupport::MaxErrorBodySize) {
                        body += b;
                    }
                }
                *hash<auto> resp = stream.getResponse();
                if (!info.error_passthru) {
                    HttpIoSupport::checkResponse(resp + {"body": body});
                }
            } catch (hash<ExceptionInfo> ex) {
                # the server must not get the data sent until now as a complete request
                try {
                    stream.cancel();
                } catch () {
                }
                HttpIoSupport::rethrowError(ex);
            }
        });
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return (bound_client ? BoundLocationOpts : HttpClientLocationOpts) + {
            "encoding_errors": EncodingErrorsOption,
        };
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return bound_client ? BoundLocationOpts : HttpClientLocationOpts;
    }

    #! Makes a request and returns the response; the response status is checked unless errors are passed through
    /** @param scheme the URI scheme
        @param location the resource URI
        @param opts optional request settings
        @param default_method the HTTP method used when not overridden by options
        @param body optional request body
        @param decode_text if @ref False, the response body is the octets of the resource: binary data after its
        content encoding is decoded, including any byte order mark of text
    */
    private hash<auto> request(string scheme, string location, *hash<auto> opts, string default_method,
            *data body, bool decode_text = True) {
        hash<HttpIoRequestInfo> info = getRequestInfo(scheme, location, opts, default_method, body);
        info.decode_text = decode_text;
        object mgr = getManager(info);
        on_exit {
            if (!bound_mgr) {
                mgr.closeAll();
            }
        }
        hash<auto> resp = HttpIoSupport::runSync(new HttpIoRequestPollOperation(mgr, info), info.timeout);
        if (!info.error_passthru) {
            HttpIoSupport::checkResponse(resp);
        }
        return resp;
    }

    #! Returns the connection manager for a request: the bound manager or a new one for the request's options
    private object getManager(hash<HttpIoRequestInfo> info) {
        return bound_mgr ?? HttpIoSupport::createManager(info.mgr_opts);
    }

    #! Returns the request settings for the given location
    /**
        @throw LOCATION-ERROR the location has no host or no URI path
    */
    private hash<HttpIoRequestInfo> getRequestInfo(string scheme, string location, *hash<auto> opts,
            string default_method, *data body) {
        hash<HttpIoRequestInfo> info;
        if (bound_info) {
            # the client already targets the right host; the location is a URI path on it, and its headers cannot
            # change the target, the credentials, the framing or the method of the client's requests (qore#8931)
            info = bound_info;
            info.path = HttpIoSupport::encodeRequestTarget(AbstractFileLocationHandler::getUriPath(location));
            HttpIoSupport::checkBoundHeaders(scheme, opts.headers);
            if (opts.headers) {
                # per-request headers are sent without changing the client's defaults
                info.headers = HttpIoSupport::mergeHeaders(info.headers, opts.headers);
            }
        } else {
            string url = scheme + "://" + location;
            hash<UrlInfo> url_info = parse_url(url);
            if (!url_info.path) {
                throw "LOCATION-ERROR", sprintf("HTTP location %y missing URI path",
                    mask_diagnostic_url(AbstractFileLocationHandler::removeUserInfo(url)));
            }
            # the user information of a URL is percent-decoded (RFC 3986 section 3.2.1; qore#9200)
            # the bool options are read only as boolean values (qore#8909)
            info = HttpIoSupport::getRequestInfo(url, <HttpIoRequestInfo>{
                "headers": {},
                "error_passthru": exists opts.error_passthru
                    && location_bool_option(url, "error_passthru", opts.error_passthru),
                "redirect_passthru": exists opts.redirect_passthru
                    && location_bool_option(url, "redirect_passthru", opts.redirect_passthru),
                "encoding_passthru": exists opts.encoding_passthru
                    && location_bool_option(url, "encoding_passthru", opts.encoding_passthru),
                "max_redirects": HttpIoSupport::DefaultMaxRedirects,
                "timeout": opts.timeout ?? HttpIoSupport::DefaultTimeout,
                "mgr_opts": opts{"connect_timeout", "timeout", "http_version", "proxy", "ssl_verify_cert",
                    "ssl_pinned_cert", "ssl_cert_data", "ssl_cert_path", "ssl_key_data", "ssl_key_path",
                    "ssl_key_password", "max_response_body_size"},
            }, decode_url_userinfo(url_info.username), decode_url_userinfo(url_info.password, True));
            info.path = HttpIoSupport::encodeRequestTarget(info.path);
        }
        info.method = opts.method ? opts.method.upr() : default_method;
        # the encoding option is assumed for text response bodies whose encoding is not determined otherwise
        if (opts.encoding) {
            info.assume_encoding = opts.encoding;
        }
        if (exists body) {
            info.body = body;
            if (!HttpIoSupport::hasHeader(info.headers, "content-type")) {
                info.headers."Content-Type" = body.typeCode() == NT_STRING
                    ? sprintf("text/plain;charset=%s", body.encoding())
                    : "application/octet-stream";
            }
        }
        return info;
    }
}

#! The settings of a request made with \c HttpClientIo
/** @since FileLocationHandler 3.0
*/
hashdecl HttpIoRequestInfo {
    #! The origin (scheme, host, and port) of the target, without user information
    string origin;
    #! The request method
    string method = "GET";
    #! The encoded request path
    string path = "/";
    #! The request headers, including any \c Authorization header for basic authentication
    hash<auto> headers = {};
    #! The request body, if any
    *data body;
    #! If error responses are returned instead of raising an exception
    bool error_passthru = False;
    #! If redirect responses are returned instead of followed
    bool redirect_passthru = False;
    #! If content encodings are not decoded
    bool encoding_passthru = False;
    #! If a text response body is decoded to a string; if @ref False, the body is the octets of the resource
    /** @since FileLocationHandler 3.0
    */
    bool decode_text = True;
    #! The encoding assumed for text response bodies whose encoding is not determined otherwise
    string assume_encoding = "ISO-8859-1";
    #! The maximum number of redirects to follow
    int max_redirects = 5;
    #! The I/O timeout in milliseconds
    int timeout = 45000;
    #! Options for a connection manager created for the request
    *hash<auto> mgr_opts;
}

#! Supporting functions for HTTP requests made with \c HttpClientIo
/** This module cannot declare a dependency on \c HttpClientIo, which depends on this module through
    \c AsyncSocketIo and \c HttpServerUtil; \c HttpClientIo is loaded when an HTTP location is used, and its objects
    are used through the \c object type.

    @since FileLocationHandler 3.0
*/
class HttpIoSupport {
    public {
        #! The lower-case names of the headers that a location of a bound handler cannot give (qore#8931)
        /** Headers that name the target or carry credentials, headers that name the client's address, headers that
            frame the message, apply to the connection or route the request through proxies (the client frames the
            request, manages the connection and chooses the proxy itself), headers that override the request
            method (a read with one could change data on the server), and headers that assert the client's identity
            to the server or ask it to act as another user; the names that start with one of
            @ref BoundRefusedHeaderPrefixes (and \c proxy itself) are refused by checkBoundHeaders() as well
        */
        const BoundRefusedHeaders = {
            # the target and the credentials
            "authorization": True,
            "cookie": True,
            "forwarded": True,
            "host": True,
            "x-host": True,
            "x-http-host-override": True,
            "x-rewrite-url": True,
            # the client's address
            "client-ip": True,
            "true-client-ip": True,
            "x-client-ip": True,
            "x-cluster-client-ip": True,
            "x-originating-ip": True,
            "x-proxyuser-ip": True,
            "x-real-ip": True,
            "cf-connecting-ip": True,
            "fastly-client-ip": True,
            "x-azure-clientip": True,
            # the path and the scheme of the request
            "front-end-https": True,
            "x-url-scheme": True,
            "x-scheme": True,
            # message framing, hop-by-hop and proxy routing headers
            "connection": True,
            "content-length": True,
            "expect": True,
            "keep-alive": True,
            "max-forwards": True,
            "te": True,
            "trailer": True,
            "transfer-encoding": True,
            "upgrade": True,
            "via": True,
            # method overrides
            "x-http-method": True,
            "x-http-method-override": True,
            "x-method-override": True,
            # the identity of the client, asserted by a trusted proxy or the TLS terminator, or another user that the
            # request acts as
            "sudo": True,
            "x-middleware-subrequest": True,
            "x-client-cert": True,
            "x-ssl-cert": True,
            "x-goog-iap-jwt-assertion": True,
            "x-arr-clientcert": True,
            # the consumer authenticated by Kong, and the user of oauth2-proxy (legacy)
            "x-credential-identifier": True,
            "x-anonymous-consumer": True,
            "gap-auth": True,
        };

        #! The lower-case prefixes of the names of the headers that a location of a bound handler cannot give
        /** Proxy routing and credentials (\c proxy-, \c x-forwarded, \c x-original-), the trusted control headers of
            Envoy (\c x-envoy-, which can choose the upstream host or rewrite the path), the client's address or user
            as set by a trusted proxy (\c x-remote-, \c x-auth-request-, \c x-webauth-, \c x-authenticated-), the
            client certificate of a TLS terminator (\c x-ssl-client-, \c ssl-client-, and the mTLS headers of
            load balancers: \c x-amzn-mtls- of AWS ALB and \c x-client-cert- of Google Cloud), the user asserted by an
            identity proxy (\c remote- of Authelia, \c x-authentik-, \c x-pomerium-, \c x-amzn-oidc-,
            \c x-goog-authenticated-user-, \c x-ms-client-principal, \c cf-access-, which also covers the
            \c CF-Access-Client-Id and \c CF-Access-Client-Secret credentials of a service token), the tokens of the
            Azure App Service token store (\c x-ms-token-), the consumer authenticated by Kong (\c x-consumer-) and
            the user to impersonate (\c impersonate-); see checkBoundHeaders() (qore#8931)
        */
        const BoundRefusedHeaderPrefixes = ("proxy-", "x-forwarded", "x-original-", "x-envoy-", "x-remote-",
            "x-auth-request-", "x-webauth-", "x-authenticated-", "x-ssl-client-", "ssl-client-", "x-amzn-mtls-",
            "x-client-cert-", "remote-", "x-authentik-", "x-pomerium-", "x-amzn-oidc-", "x-goog-authenticated-user-",
            "x-ms-client-principal", "cf-access-", "x-ms-token-", "x-consumer-", "impersonate-");

        #! The encoding assumed for text responses without a \c charset if no encoding is given
        /** ISO-8859-1, the default character set of text media types in HTTP/1.1 (RFC 2616), as assumed by
            @ref Qore::HTTPClient "HTTPClient"
        */
        const DefaultAssumedEncoding = "ISO-8859-1";

        #! The number of bytes examined at the start of a text body to determine its encoding
        /** The size of the WHATWG MIME Sniffing resource header; see
            @ref Qore::get_http_body_encoding() "get_http_body_encoding()"
        */
        const EncodingSniffSize = 1445;

        #! The module providing the HTTP transport
        const ModuleName = "HttpClientIo";

        #! The connection manager class
        const ManagerClass = "HttpClientIo::HttpClientConnectionManager";

        #! The connection manager options type
        const ManagerOptionsType = "HttpClientIo::HttpClientConnectionManagerOptions";

        #! The origin TLS credentials type
        const OriginTlsCredentialsType = "HttpClientIo::HttpClientOriginTlsCredentials";

        #! Maps \c http_version location option values to connection manager protocol values
        const ProtocolMap = {
            "auto": "auto",
            "1.0": "h1",
            "1.1": "h1",
            "2.0": "h2",
            "3.0": "h3",
        };

        #! The default maximum number of redirects followed
        const DefaultMaxRedirects = 5;

        #! The default I/O timeout in milliseconds
        const DefaultTimeout = 45000;

        #! The maximum size of an error response body read for an exception
        const MaxErrorBodySize = 64 * 1024;

        #! The size of chunks sent from an output stream
        const StreamChunkSize = 64 * 1024;

        #! The content encodings accepted in responses
        const AcceptEncoding = "gzip,deflate,br,zstd,bzip2";

        #! Maps content codings to decompression algorithms
        const CodingAlgorithms = {
            "gzip": COMPRESSION_ALG_GZIP,
            "deflate": COMPRESSION_ALG_ZLIB,
            "bzip2": COMPRESSION_ALG_BZIP2,
            "br": COMPRESSION_ALG_BROTLI,
            "zstd": COMPRESSION_ALG_ZSTD,
        };

        #! Reason phrases for responses that do not carry one (HTTP/2 and HTTP/3)
        const ReasonPhrases = {
            "100": "Continue",
            "101": "Switching Protocols",
            "200": "OK",
            "201": "Created",
            "202": "Accepted",
            "203": "Non-Authoritative Information",
            "204": "No Content",
            "205": "Reset Content",
            "206": "Partial Content",
            "300": "Multiple Choices",
            "301": "Moved Permanently",
            "302": "Found",
            "303": "See Other",
            "304": "Not Modified",
            "307": "Temporary Redirect",
            "308": "Permanent Redirect",
            "400": "Bad Request",
            "401": "Unauthorized",
            "402": "Payment Required",
            "403": "Forbidden",
            "404": "Not Found",
            "405": "Method Not Allowed",
            "406": "Not Acceptable",
            "407": "Proxy Authentication Required",
            "408": "Request Timeout",
            "409": "Conflict",
            "410": "Gone",
            "411": "Length Required",
            "412": "Precondition Failed",
            "413": "Content Too Large",
            "414": "URI Too Long",
            "415": "Unsupported Media Type",
            "416": "Range Not Satisfiable",
            "417": "Expectation Failed",
            "421": "Misdirected Request",
            "422": "Unprocessable Content",
            "425": "Too Early",
            "426": "Upgrade Required",
            "428": "Precondition Required",
            "429": "Too Many Requests",
            "431": "Request Header Fields Too Large",
            "451": "Unavailable For Legal Reasons",
            "500": "Internal Server Error",
            "501": "Not Implemented",
            "502": "Bad Gateway",
            "503": "Service Unavailable",
            "504": "Gateway Timeout",
            "505": "HTTP Version Not Supported",
        };
    }

    #! Creates a connection manager from HTTP location options
    /** Redirects are always returned by the connection manager, so that they are followed and reported by
        @ref HttpIoRequestPollOperation, and cookies are not stored

        @param opts location options: \c connect_timeout, \c timeout, \c http_version, \c proxy,
        \c ssl_verify_cert, \c ssl_pinned_cert, \c ssl_trust_store, \c sensitive_headers, and the client certificate and
        key options

        @return an \c HttpClientIo::HttpClientConnectionManager object

        @throw LOCATION-ERROR invalid \c http_version value; \c ssl_verify_cert is not a boolean value (a \c bool, an
        \c int or a boolean string, as for \c HttpClientIo::http_client_bool_option())
    */
    static object createManager(*hash<auto> opts) {
        load_module(ModuleName);
        # a string that is not valid in its encoding is no version: it cannot be looked up (UTF-16) nor written
        # (qore#9006)
        *string protocol = (opts.http_version.typeCode() == NT_STRING && !opts.http_version.isEncodingValid())
            ? NOTHING : ProtocolMap{opts.http_version ?? "auto"};
        if (!protocol) {
            throw "LOCATION-ERROR", sprintf("invalid http_version %s; expecting one of: %y",
                location_error_text(opts.http_version), keys ProtocolMap);
        }
        hash<auto> mgr_opts = {
            "protocol": protocol,
            "redirect_passthru": True,
            "enable_cookies": False,
        };
        # like HTTPClient, without ssl_verify_cert the process-wide TLS verification mode applies (qore#8721); the
        # callers give options that checkOptions() has made strict (qore#8857, qore#8897), and the value is read
        # with the rule of the other HTTP clients too, so that a bool option of another form never turns
        # verification off whatever the caller (qore#8875)
        if (exists opts.ssl_verify_cert) {
            mgr_opts.ssl_verify_mode = call_function(ModuleName + "::http_client_bool_option", "ssl_verify_cert",
                opts.ssl_verify_cert, "LOCATION-ERROR") ? SSL_VERIFY_PEER : SSL_VERIFY_NONE;
        }
        # the certificate pinned for the server takes precedence over ssl_verify_cert (qore#8723)
        if (exists opts.ssl_pinned_cert) {
            mgr_opts.ssl_pinned_cert = opts.ssl_pinned_cert;
        }
        # the CA certificates that the server is verified against instead of the default ones of the system
        if (opts.ssl_trust_store) {
            mgr_opts.ssl_trust_store = opts.ssl_trust_store;
        }
        if (opts.connect_timeout) {
            mgr_opts.connect_timeout = opts.connect_timeout;
        }
        if (opts.timeout) {
            mgr_opts.request_timeout = opts.timeout;
        }
        if (opts.proxy.val()) {
            mgr_opts.proxy_url = opts.proxy;
        }
        if (opts.max_response_body_size) {
            mgr_opts.max_response_body_size = opts.max_response_body_size;
        }
        # the headers that the client declares as credentials are not sent to another origin on a redirect
        if (opts.sensitive_headers) {
            mgr_opts.sensitive_headers = opts.sensitive_headers;
        }
        *data cert = opts.origin_tls_credentials.cert
            ? NOTHING
            : (exists opts.ssl_cert_data
                ? opts.ssl_cert_data
                : (opts.ssl_cert_path.val() ? readCredentialFile(opts.ssl_cert_path, "certificate") : NOTHING));
        *data key = opts.origin_tls_credentials.key
            ? NOTHING
            : (exists opts.ssl_key_data
                ? opts.ssl_key_data
                : (opts.ssl_key_path.val() ? readCredentialFile(opts.ssl_key_path, "private key") : NOTHING));
        if (opts.origin_tls_credentials) {
            hash<auto> creds = opts.origin_tls_credentials;
            if (!creds.cert && exists cert) {
                creds.cert = new SSLCertificate(cert);
            }
            if (!creds.key && exists key) {
                creds.key = new SSLPrivateKey(key, opts.ssl_key_password);
            }
            TypedHash cred_th(OriginTlsCredentialsType);
            mgr_opts.origin_tls_credentials = cred_th.doCast(creds);
        } else {
            if (exists cert) {
                mgr_opts.client_cert = new SSLCertificate(cert);
            }
            if (exists key) {
                mgr_opts.client_pk = new SSLPrivateKey(key, opts.ssl_key_password);
            }
        }
        TypedHash th(ManagerOptionsType);
        return create_object(ManagerClass, th.doCast(mgr_opts));
    }

    #! Reads the client certificate or private key file of a location without giving its path in an error
    /** The paths of a connection are secret
        (\c ConnectionProvider::HttpConnection::HttpFileLocationSecretOptions), so an error that reads the file is
        raised again with its code and error number, but without the path (qore#8931)

        @param path the path of the file
        @param what the credential in the file, for the error message
    */
    private static string readCredentialFile(string path, string what) {
        try {
            return EnvReferenceProof::readLocation(path, string sub (string p) {
                return ReadOnlyFile::readTextFile(p);
            });
        } catch (hash<ExceptionInfo> ex) {
            *int err = ex.arg.typeCode() == NT_INT ? ex.arg : NOTHING;
            throw ex.err, sprintf("the client %s file of the location cannot be read%s", what,
                exists err ? ": " + strerror(err) : ""), err;
        }
    }

    #! Returns @ref True if the object provides the API of an \c HttpClientIo::HttpClientConnectionManager
    static bool isConnectionManager(object obj) {
        return obj.hasCallableMethod("acquireConnectionAsync") && obj.hasCallableMethod("acquireStream")
            && obj.hasCallableMethod("acquireAndStartStreaming");
    }

    #! Returns request settings for the given URL
    /** The origin, the path and the user information are taken from one reading of the URL (see
        @ref Util::get_http_url_reading() "get_http_url_reading()")

        @param url the target URL; the path is used as the request path
        @param info the settings to update
        @param username the username for HTTP basic authentication, if any
        @param password the password for HTTP basic authentication, if any

        @return the settings with the origin, path, and headers set

        @throw LOCATION-ERROR the URL has no host
    */
    static hash<HttpIoRequestInfo> getRequestInfo(string url, hash<HttpIoRequestInfo> info, *string username,
            *string password) {
        if (url !~ /^[a-zA-Z][a-zA-Z0-9+.-]*:\/\//) {
            url = "http://" + url;
        }
        # one reading of the URL for the origin and the user information (qore#8827)
        *hash<HttpUrlReading> r = get_http_url_reading(url);
        if (!r) {
            throw "LOCATION-ERROR", sprintf("HTTP location %y has no host",
                mask_diagnostic_url(AbstractFileLocationHandler::removeUserInfo(url)));
        }
        info.origin = r.origin;
        info.path = r.target.val() ? r.target : "/";
        if (info.path !~ /^\//) {
            info.path = "/" + info.path;
        }
        info.headers = mergeHeaders({
            "Accept": "*/*",
            "Accept-Encoding": AcceptEncoding,
        }, info.headers);
        if (username.val() && !hasHeader(info.headers, "authorization")) {
            info.headers.Authorization = "Basic " + make_base64_string(username + ":" + (password ?? ""));
        }
        return info;
    }

    #! Refuses the request headers of a location of a bound handler that could change the target, the credentials,
    #! the identity, the client's address, the path, the scheme, the framing or the method of the client's requests
    /** A handler bound to a client sends its requests with the client's target and credentials; a location's
        \c headers option cannot give a header listed in @ref BoundRefusedHeaders or whose name starts with one of
        @ref BoundRefusedHeaderPrefixes (or is \c Proxy), a <tt>:</tt>-prefixed header, nor a header name that is
        not an HTTP token (checked before it is lower-cased).  Names are compared without case, and with every
        character other than a letter or a digit (such as \c "_" or \c ".") taken as \c "-", as servers that map
        header names to variables can fold them, so \c X.Forwarded.For and \c X_Forwarded_For are refused like
        \c X-Forwarded-For (qore#8931)

        @param scheme the scheme of the location, for the error message
        @param hdr the \c headers option of the location

        @throw LOCATION-ERROR the option is not a hash, or a header is not allowed; the error names a header whose
        name is an HTTP token, but never a value, and gives no character of a name that is not a token (only its length
        and the offset of its first character that is not allowed)
    */
    static checkBoundHeaders(string scheme, auto hdr) {
        if (exists hdr && hdr.typeCode() != NT_HASH) {
            throw "LOCATION-ERROR", sprintf("%s location of a handler bound to a client: the headers option must be "
                "a hash; got type %y instead", scheme, hdr.type());
        }
        foreach string name in (keys hdr) {
            # the name is checked before it is lower-cased, as lwr() maps some non-ASCII characters (such as the
            # Kelvin sign) to ASCII letters (qore#8931)
            string lname;
            # "\z" and not "$", which also matches before a final newline
            if (name =~ /^[!#$%&'*+.^_`|~0-9A-Za-z-]+\z/) {
                lname = name.lwr();
                lname =~ s/[^a-z0-9]/-/g;
            }
            bool refused = !lname.val() || BoundRefusedHeaders{lname} || lname == "proxy";
            if (!refused) {
                foreach string prefix in (BoundRefusedHeaderPrefixes) {
                    if (lname.startsWith(prefix)) {
                        refused = True;
                        break;
                    }
                }
            }
            if (refused) {
                # a name that is not a token is not given, as a value or a secret can be in it (a header given as
                # "name: value"): only its length and the offset of its first character that is not allowed
                string desc;
                if (lname.val()) {
                    desc = sprintf("the %y header", name);
                } else {
                    *string prefix = (name =~ x/^([!#$%&'*+.^_`|~0-9A-Za-z-]*)/)[0];
                    desc = sprintf("the header whose name is not an HTTP token (length %d, first character that is "
                        "not allowed at offset %d)", name.length(), (prefix ?? "").length());
                }
                throw "LOCATION-ERROR", sprintf("%s location of a handler bound to a client: %s cannot be given in the "
                    "location's headers option, as it would change the target, the credentials, the identity, the "
                    "client's address, the path, the scheme, the framing or the method of the client's requests",
                    scheme, desc);
            }
        }
    }

    #! Returns @ref True if the headers have a header with the given lower-case name
    static bool hasHeader(*hash<auto> hdr, string name) {
        foreach string key in (keys hdr) {
            if (key.lwr() == name) {
                return True;
            }
        }
        return False;
    }

    #! Merges headers case-insensitively; headers in \a hdr replace headers with the same name in \a base
    static hash<auto> mergeHeaders(*hash<auto> base, *hash<auto> hdr) {
        # the headers are merged in an "auto!" local: either hash may be narrowed (e.g. hash<string, string> for the
        # default headers and hash<string, int> for {"X-Count": 1}), and adding a header of another type would throw
        hash<auto!> rv = base ?? {};
        foreach hash<auto> i in (hdr.pairIterator()) {
            rv -= (map $1, keys rv, $1.lwr() == i.key.lwr());
            rv{i.key} = i.value;
        }
        return rv;
    }

    #! Percent-encodes the characters that cannot be sent in a request target
    /** Percent-encoded octets and URI delimiters are kept exactly as given, so an encoded delimiter is never
        decoded
    */
    static string encodeRequestTarget(string target) {
        return HttpRedirectFollower::encodeTarget(target);
    }

    #! Returns all content codings of a \c Content-Encoding value in header order (order applied)
    static list<string> getContentCodings(auto content_encoding, bool allow_unsupported = False) {
        return call_static_method("HttpClientIo::HttpClientStreamHandle", "getContentCodings", content_encoding,
            allow_unsupported);
    }

    #! Returns the first content coding of a \c Content-Encoding value if the body is to be decoded
    static *string getContentCoding(auto content_encoding) {
        return call_static_method("HttpClientIo::HttpClientStreamHandle", "getContentCoding", content_encoding);
    }

    #! Returns the reason phrase of a response
    static string getStatusMessage(hash<auto> resp) {
        return resp.status_message ?? ReasonPhrases{resp.status_code} ?? "<no message>";
    }

    #! Returns the response headers for an exception argument with their credentials masked (qore#8885)
    /** The headers are masked with @ref HttpServer::http_mask_value() "http_mask_value()", which masks a URL with
        credentials in a header such as \c Location and the values of credential headers such as \c Set-Cookie; the
        module is loaded at run time, as it requires this module

        @param hdr the response headers

        @return the headers masked; if the masking function cannot be loaded, every value is \c "<masked>"
    */
    static hash<auto> maskResponseHeaders(*hash<auto> hdr) {
        if (!hdr) {
            return {};
        }
        try {
            load_module("HttpServerUtil");
            return call_function("HttpServer::http_mask_value", hdr);
        } catch () {
            # fails closed
            return map {$1: "<masked>"}, keys hdr;
        }
    }

    #! Returns the status message of a response with the user information of its URLs masked (qore#9392)
    /** The message is masked with @ref HttpServer::http_mask_text_url_user_info() "http_mask_text_url_user_info()";
        the module is loaded at run time, as it requires this module

        @param msg the status message

        @return the message masked; if the masking function cannot be loaded, \c "<masked>"
    */
    static string maskStatusMessage(string msg) {
        try {
            load_module("HttpServerUtil");
            return call_function("HttpServer::http_mask_text_url_user_info", msg);
        } catch () {
            # fails closed
            return "<masked>";
        }
    }

    #! Raises \c HTTP-CLIENT-RECEIVE-ERROR if the response has an error status, like @ref Qore::HTTPClient "HTTPClient"
    /** @param resp the response

        @throw HTTP-CLIENT-RECEIVE-ERROR the response has an error status; the argument has the response headers
        and the \c status_code, \c status_message, and \c body keys
    */
    static checkResponse(hash<auto> resp) {
        int code = resp.status_code;
        if (code >= 100 && code < 300) {
            return;
        }
        # the status message can hold a URL with credentials too (qore#9392)
        string msg = maskStatusMessage(getStatusMessage(resp));
        throw "HTTP-CLIENT-RECEIVE-ERROR", sprintf("HTTP status code %d received: message: %s", code, msg),
            HttpIoSupport::maskResponseHeaders(resp.headers) + {
                "status_code": code,
                "status_message": msg,
                "body": resp.body,
            };
    }

    #! Rethrows an exception of the transport with the error code of @ref Qore::HTTPClient "HTTPClient"
    /** @throw SOCKET-TIMEOUT the request timed out
    */
    static rethrowError(hash<ExceptionInfo> ex) {
        if (ex.err == "HTTPCLIENT-TIMEOUT") {
            throw "SOCKET-TIMEOUT", ex.desc, ex.arg;
        }
        throw ex.err, ex.desc, ex.arg;
    }

    #! Returns the value of a header that has one value; the first one is used if it was sent more than once
    static *string getHeaderValue(auto value) {
        return value.typeCode() == NT_LIST ? value[0] : value;
    }

    #! Returns the body of a response as a string
    /** A text body has already been decoded by the rules shared by all HTTP clients (see
        @ref Qore::decode_http_body() "decode_http_body()"); a body of a type that is not text is returned as a
        string in the assumed encoding

        @param resp the response
        @param assumed_encoding the encoding assumed for text whose encoding is not determined otherwise

        @return the body of the response as a string
    */
    static string getStringBody(hash<auto> resp, string assumed_encoding) {
        auto body = resp.body;
        switch (body.typeCode()) {
            case NT_NOTHING:
                return "";
            case NT_BINARY:
                return body.toString(assumed_encoding);
        }
        return body;
    }

    #! Drives a poll operation on the calling thread and returns its output
    /** @param op the poll operation
        @param timeout_ms the maximum time to wait for any I/O event; 0 means no limit

        @return the output of the poll operation

        @throw HTTP-IO-ERROR the request ended without a response
        @throw SOCKET-TIMEOUT no I/O event occurred within \a timeout_ms
    */
    static auto runSync(Qore::AbstractPollOperation op, int timeout_ms) {
        date last = now_us();
        while (!op.goalReached()) {
            *hash<SocketPollInfo> info = op.continuePoll();
            if (op.goalReached()) {
                break;
            }
            if (!info) {
                throw "HTTP-IO-ERROR", sprintf("the request %y ended without a response", op.getGoal());
            }
            # a timeout of 0 means no limit; the operation enforces the deadlines of its connection manager
            int remaining = 1000;
            if (timeout_ms > 0) {
                remaining = timeout_ms - (now_us() - last).durationMilliseconds();
                if (remaining <= 0) {
                    op.abort();
                    throw "SOCKET-TIMEOUT", sprintf("timeout waiting %d ms for a response to %s", timeout_ms,
                        op.getGoal());
                }
            }
            if (Socket::poll((info,), remaining)) {
                last = now_us();
            }
        }
        return op.getOutput();
    }
}

#! A non-blocking HTTP request made with \c HttpClientIo; follows and reports redirects
/** The request is made with an \c HttpClientIo::HttpClientRequestPollOperation, which follows redirects with the
    rules shared by all HTTP clients and uses the cookie jar of the connection manager.

    The output is a hash with the \c status_code, \c status_message, \c http_version, \c protocol, \c headers
    (lower-case names), \c headers_raw, \c body, \c effective_url, and \c redirects keys; the body is decoded
    according to its content encoding unless the \c encoding_passthru option is set.  In stream mode the output is
    available once the final response headers have been received, and it has the \c stream, \c initial_body, and
    \c complete keys instead of \c body.

    No I/O is performed on the calling thread: connection readiness is waited for with the connection manager's
    event notifiers, and the response is read from the stream as it arrives.

    @since FileLocationHandler 3.0
*/
class HttpIoRequestPollOperation inherits Qore::AbstractPollOperation<auto> {
    public {
        #! The class of the request operation
        const OperationClass = "HttpClientIo::HttpClientRequestPollOperation";
        #! The type of the options of the request operation
        const OptionsType = "HttpClientIo::HttpClientRequestPollOptions";
    }

    private {
        #! The request operation
        object op;
        #! If the output is available once the final response headers have been received
        bool stream_mode;
        #! The output
        *hash<auto> output;
        #! Serializes the caller and an async I/O controller worker
        Mutex m();
    }

    #! Creates the operation
    /** @param mgr the \c HttpClientIo::HttpClientConnectionManager to use
        @param info the request settings
        @param stream_mode if @ref True, the output is available once the final response headers have been received
    */
    constructor(object mgr, hash<HttpIoRequestInfo> info, bool stream_mode = False) {
        self.stream_mode = stream_mode;
        # a handler bound to a connection manager did not load the module yet
        load_module(HttpIoSupport::ModuleName);
        TypedHash th(OptionsType);
        # the request target is given separately and never joined to the origin and parsed with it, where a ':' and
        # an '@' in it could be read as user information and the text after the '@' as the host (qore#8827)
        op = create_object(OperationClass, mgr, info.origin, info.method, info.headers, info.body,
            th.doCast({
                "path": info.path,
                "goal": sprintf("HTTP %s %s%s", info.method, info.origin, info.path),
                "keep_stream": stream_mode,
                "timeout": info.timeout,
                "max_redirects": info.max_redirects,
                "redirect_passthru": info.redirect_passthru,
                "decode_content": !info.encoding_passthru,
                "decode_text": info.decode_text,
                "assume_encoding": info.assume_encoding,
            }));
    }

    #! Returns the goal
    string getGoal() {
        return op.getGoal();
    }

    #! Returns the state
    string getState() {
        return op.getState();
    }

    #! Returns @ref True once the output is available
    bool goalReached() {
        return op.goalReached();
    }

    #! Returns the output, or @ref nothing if the request is not complete
    auto getOutput() {
        AutoLock al(m);
        if (!exists output && op.goalReached()) {
            hash<auto> resp = op.getOutput();
            output = {
                "status_code": resp.status_code,
                "status_message": resp.status_message,
                "http_version": resp.http_version,
                "protocol": resp.protocol,
                "headers": resp.headers,
                "headers_raw": resp.headers_raw,
                "effective_url": resp.effective_url,
                "redirects": resp.redirects ?? (),
            };
            if (stream_mode) {
                output += {
                    "stream": op.getStream(),
                    "initial_body": op.getInitialBody(),
                    "complete": op.isStreamComplete(),
                };
            } else if (exists resp.body) {
                output.body = resp.body;
            }
        }
        return output;
    }

    #! Continues the request
    /** @return a poll hash while the request needs more I/O, @ref nothing once the output is available

        @throw SOCKET-TIMEOUT a request timed out
        @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED the maximum number of redirects was exceeded
        @throw HTTP-CLIENT-REDIRECT-ERROR a redirect cannot be followed
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL a redirect location has an unsupported scheme

        @note Other errors of the transport are raised as well, for example \c HTTPCLIENT-CONNECT-ERROR
    */
    *hash<SocketPollInfo> continuePoll() {
        try {
            return op.continuePoll();
        } catch (hash<ExceptionInfo> ex) {
            HttpIoSupport::rethrowError(ex);
        }
    }

    #! Aborts the request
    abort() {
        op.abort();
    }

    #! Aborts the request if it was canceled or failed in an async I/O controller
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (result.canceled || result.ex) {
            op.abort();
        }
    }
}

#! A poller returning the body of the response of an @ref HttpIoRequestPollOperation
/** @since FileLocationHandler 3.0
*/
class HttpIoBodyPollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        #! The request
        HttpIoRequestPollOperation op;
    }

    #! Creates the object
    constructor(HttpIoRequestPollOperation op) {
        self.op = op;
    }

    #! Returns the goal of the request
    string getGoal() {
        return op.getGoal();
    }

    #! Returns the state of the request
    string getState() {
        return op.getState();
    }

    #! Returns @ref True once the response has been received
    bool goalReached() {
        return op.goalReached();
    }

    #! Continues the request
    *hash<SocketPollInfo> continuePoll() {
        return op.continuePoll();
    }

    #! Returns the response body, or @ref nothing if the request is not complete
    auto getOutput() {
        return op.getOutput().body;
    }

    #! Aborts the request
    abort() {
        op.abort();
    }

    #! Forwards completion to the request
    nothing onComplete(hash<SocketPollResultInfo> result) {
        op.onComplete(result);
    }
}

#! An input stream reading the response body from an \c HttpClientIo stream
/** @since FileLocationHandler 3.0
*/
#! An input stream that returns the given data before the data of another stream
/** Used to read the start of a body to determine its character encoding before the body is read as text
*/
class HttpIoPrefixInputStream inherits Qore::InputStream {
    private {
        #! The data returned first
        binary prefix;
        #! The stream read after the prefix
        Qore::InputStream stream;
    }

    #! Creates the object
    /** @param prefix the data returned first
        @param stream the stream read after the prefix
    */
    constructor(binary prefix, Qore::InputStream stream) {
        self.prefix = prefix;
        self.stream = stream;
    }

    #! Reads data from the stream
    /** @param limit the maximum number of bytes to read

        @return the data read, or @ref nothing at the end of the stream
    */
    *binary read(int limit) {
        if (!prefix) {
            return stream.read(limit);
        }
        binary b;
        if (limit > 0 && prefix.size() > limit) {
            b = prefix.substr(0, limit);
            prefix = prefix.substr(limit);
        } else {
            b = prefix;
            prefix = binary();
        }
        return b;
    }

    #! Returns the next byte without reading it, or -1 at the end of the stream
    int peek() {
        return prefix ? prefix[0] : stream.peek();
    }
}

class HttpIoInputStream inherits Qore::InputStream {
    private {
        #! The stream
        object stream;
        #! Data received and not yet read
        list<binary> pending = ();
        #! True once the end of the stream has been received
        bool done;
        #! The I/O timeout in milliseconds
        int timeout_ms;
        #! A connection manager owned by the stream and closed at the end of the stream
        *object mgr;
    }

    private:internal {
        #! The identity of the object that the constructor created
        /** A copy has the members of the original, also this one, but another identity, so the destructor of a copy,
            also of one that failed, does nothing
        */
        *string holder_id;
    }

    #! Creates the object
    /** @param stream the \c HttpClientIo::HttpClientStreamHandle
        @param initial_body data already received
        @param done @ref True if the end of the stream has already been received
        @param timeout_ms the I/O timeout in milliseconds
        @param mgr a connection manager owned by the stream, closed at the end of the stream
    */
    constructor(object stream, list<binary> initial_body, bool done, int timeout_ms, *object mgr) {
        holder_id = get_object_unique_hash(self);
        self.stream = stream;
        pending = select initial_body, $1.size();
        self.done = done;
        self.timeout_ms = timeout_ms;
        self.mgr = mgr;
        if (done) {
            release();
        }
    }

    #! Objects of this class cannot be copied
    /** A copy would share the response with the original

        @throw COPY-ERROR always
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied", self.className());
    }

    #! Cancels the request if the stream was not read to the end
    destructor() {
        if (get_object_unique_hash(self) != holder_id) {
            return;
        }
        if (!done) {
            try {
                stream.cancel();
            } catch () {
            }
            release();
        }
    }

    #! Reads data from the stream
    /** @param limit the maximum number of bytes to read

        @return the data read, or @ref nothing at the end of the stream

        @throw SOCKET-TIMEOUT no data was received within the I/O timeout
    */
    *binary read(int limit) {
        while (!pending && !done) {
            fill();
        }
        if (!pending) {
            return;
        }
        binary b = shift pending;
        if (limit > 0 && b.size() > limit) {
            unshift pending, b.substr(limit);
            b = b.substr(0, limit);
        }
        return b;
    }

    #! Returns the next byte without reading it, or -1 at the end of the stream
    /** @throw SOCKET-TIMEOUT no data was received within the I/O timeout
    */
    int peek() {
        while (!pending && !done) {
            fill();
        }
        return pending ? pending[0][0] : -1;
    }

    #! Receives the next data from the stream
    private fill() {
        auto data;
        try {
            data = stream.readData(0);
            if (!exists data) {
                if (stream.isDone()) {
                    finish();
                    return;
                }
                data = stream.readData(timeout_ms);
                if (!exists data) {
                    if (stream.isDone()) {
                        finish();
                        return;
                    }
                    throw "SOCKET-TIMEOUT", sprintf("timeout waiting %d ms for response data", timeout_ms);
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            finish();
            HttpIoSupport::rethrowError(ex);
        }
        if (data.typeCode() == NT_HASH) {
            if (data.error) {
                finish();
                throw data.error.err ?? "HTTP-IO-ERROR", data.error.desc ?? sprintf("%y", data.error), data.error;
            }
            if (exists data.body && data.body.size()) {
                pending += binary(data.body);
            }
            if (data.end_stream) {
                finish();
            }
            return;
        }
        if (data.size()) {
            pending += binary(data);
        }
    }

    #! Marks the end of the stream
    private finish() {
        done = True;
        release();
    }

    #! Closes an owned connection manager
    private release() {
        if (mgr) {
            try {
                mgr.closeAll();
            } catch () {
            }
            remove mgr;
        }
    }
}
}
