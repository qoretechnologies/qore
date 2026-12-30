# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerRest.qc module for returning file data from a URL-like location string

/*  FileLocationHandlerRest Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
#! The class for handling "rest(s)://"" locations
/** Requests are made with a \c RestClientIo::RestClientIo client; see @ref filelocationhandler_http.

    A handler normally builds its own client for each request from the location URL.  It can instead be bound to
    an already-authenticated client, in which case the location is a URI path on that client's target rather than
    a URL; this is how a REST connection provides a native file location handler without reimplementing
    authentication, connection pooling, or token refresh.

    @note An unbound handler does not support writing to output streams; a bound handler does, by buffering the
    data written and sending it when the stream is closed

    @see @ref FileLocationHandler::FileLocationHandler::getRestHandlerForClient() "FileLocationHandler::getRestHandlerForClient()"
*/
class FileLocationHandlerRest inherits AbstractFileLocationHandler {
    private {
        #! The already-authenticated client this handler is bound to, if any
        *object bound_client;

        #! The asynchronous client used for requests by a bound handler, if the bound client is supported
        *object bound_rest;

        #! True if code restricted from the network bound the handler to its client (qore#6959)
        bool bound_by_restricted;
    }

    #! Creates a handler that builds a client for each request from the location URL
    constructor() {
    }

    #! Creates a handler bound to an already-authenticated client
    /** @param client the client to use for every request: a \c RestClientIo::RestClientIo object (or a subclass),
        which is used for requests, or a synchronous \c RestClient::RestClient object, in which case requests are
        made with a \c RestClientIo::RestClientIo object created with its constructor options and connection path

        @note
        - When bound, the location is a URI path on the client's target rather than a URL, and the handler
          neither configures nor closes the client
        - The operations of a handler bound to another kind of object raise \c UNIMPLEMENTED
    */
    constructor(object client) {
        # the handler is not a capability of the host if code restricted from the network bound it (qore#6959)
        bound_by_restricted = SandboxManager::isLentToRestricted(DOM_NETWORK);
        bound_client = client;
        bound_rest = RestIoSupport::getAsyncClient(client);
    }

    #! Returns @ref True if this handler is bound to an already-authenticated client
    private bool isBoundImpl() {
        return exists bound_client;
    }

    public {
        #! Valid REST location options
        /** @see @ref RestClient::RestClient::constructor "RestClient::constructor()" for supported options
        */
        const RestClientLocationOpts = {
            "connect_timeout": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "Connection timeout in milliseconds",
            },
            "content_encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The content encoding (compression algorithm) for sending (if `send_encoding` is not set) "
                    "and receiving",
            },
            "data": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The data serialization option to use",
                "default_value": "auto",
            },
            "error_passthru": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "Error responses will be passed to the caller instead of causing an exception to be raised",
            },
            "headers": <FileHandlerOptionInfo>{
                "type": "hash",
                "desc": "An optional hash of headers to send with the request",
                "sensitive_entries_rule": "http-headers",
            },
            "http_version": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The HTTP version to use",
                "default_value": "1.1",
            },
            "max_redirects": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "The maximum number of redirect responses to process",
                "default_value": 5,
            },
            "method": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The HTTP method to use; if not given then `GET` is used for reads, and `POST` is used for "
                    "writes",
            },
            "proxy": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The proxy URL for connecting through a proxy",
                "sensitive": True,
            },
            "redirect_passthru": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "Redirect responses will be passed to the caller instead of followed",
            },
            "send_encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The content encoding (compression algorithm) to use when sending data",
            },
            "ssl_cert_data": <FileHandlerOptionInfo>{
                "type": "data",
                "desc": "The X.509 certificate data in PEM format (string) or in DER format (binary); if this "
                    "option is set, then `ssl_cert_path` is ignored",
            },
            "ssl_cert_path": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "A path to an X.509 client certificate file in PEM format; if this option is used, then the "
                    "calling context must not be restricted with sandbox restriction `PO_NO_FILESYSTEM` which is "
                    "checked at runtime",
            },
            "ssl_key_data": <FileHandlerOptionInfo>{
                "type": "data",
                "sensitive": True,
                "desc": "The X.509 private key data in PEM format (string) or in DER format (binary); if this "
                    "option is set, then `ssl_key_path` is ignored",
            },
            "ssl_key_path": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "A path to a private key file in PEM format; if this option is used, then the "
                    "calling context must not be restricted with sandbox restriction `PO_NO_FILESYSTEM` which is "
                    "checked at runtime",
            },
            "ssl_key_password": <FileHandlerOptionInfo>{
                "type": "string",
                "sensitive": True,
                "desc": "The password to the private key given with `ssl_key_path`",
            },
            "ssl_pinned_cert": <FileHandlerOptionInfo>{
                "type": "data",
                "desc": "The X.509 certificate pinned for the server in PEM format (string) or in DER format "
                    "(binary); if set, the server is accepted if and only if its certificate is this certificate, "
                    "without verifying the certificate chain and the host name; the pin takes precedence over "
                    "`ssl_verify_cert`",
            },
            "ssl_verify_cert": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "The server's certificate will only be accepted if it's verified",
            },
            "swagger": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The location of a Swagger schema to use for message validation",
            },
            "swagger_base_path": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "In case a REST validator is used, the base path in the schema can be overridden "
                    "with this option (applies to any REST validator; not just Swagger validators)",
            },
            "timeout": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "I/O timeout in milliseconds",
            },
        };

        #! Location options supported when the handler is bound to a client
        /** Every other option in @ref RestClientLocationOpts configures the construction of a client, which a
            bound handler does not do; accepting one would silently ignore it
        */
        const BoundLocationOpts = {
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "The string encoding for any strings returned or sent",
            },
            "headers": RestClientLocationOpts.headers,
            "method": RestClientLocationOpts.method,
        };
    }

    #! The network for the code that calls it, unless the handler is bound to a client that it was given (qore#6959),
    #! and the domains of the local files and the schema location that the options name (qore#7806)
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        # a client that restricted code bound is not a capability of the host (qore#6959); the certificate and key
        # files and the schema location that the options name are read for the caller (qore#7806)
        return ((isBoundImpl() && !bound_by_restricted) ? 0 : DOM_NETWORK)
            | AbstractFileLocationHandler::getOptionCallerDomains(opts);
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts0 read options

        @return the string of the file's contents, if it can be retrieved

        @throw REST-DATA-ERROR the response to a \c rest(s):// location was deserialized to a data type that cannot be
        converted to a string; a handler bound to a client returns the response as received

        @note This method can throw any exception related to making a REST call as well
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts0) {
        return getResponseText(scheme, location, opts0, requestText(scheme, location, opts0));
    }

    #! Retrieves a text file and the way that it came from the given location
    /** The text is that of @ref getTextFileImpl(); the redirects are those that the client followed

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the text and the way that it came

        @throw REST-DATA-ERROR the response to a \c rest(s):// location was deserialized to a data type that cannot be
        converted to a string; a handler bound to a client returns the response as received

        @note This method can throw any exception related to making a REST call

        @since FileLocationHandler 3.11
    */
    private hash<FileTextResult> getTextResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> resp = requestText(scheme, location, opts);
        return FileLocationHandlerHttp::getIoTextResult(getResponseText(scheme, location, opts, resp),
            getResourceRequestedLocation(scheme, location), resp);
    }

    #! Makes the request for a text file
    private hash<auto> requestText(string scheme, string location, *hash<auto> opts0) {
        return request(scheme, location, FileLocationHandlerRest::getTextOptions(opts0), "GET");
    }

    #! Returns the options of a request for text: any type of content is accepted unless the options say otherwise
    private static *hash<auto> getTextOptions(*hash<auto> opts0) {
        # a caller's literal may be narrowed (e.g. hash<string, string>), and adding the headers would throw
        *hash<auto!> opts = opts0;
        # make sure we can accept any Content-Type; a headers option that is not a hash is refused by startRequest()
        if (!exists opts.headers || (opts.headers.typeCode() == NT_HASH && !opts.headers.Accept)) {
            # the caller's headers may be narrowed too
            hash<auto!> headers = opts.headers ?? {};
            headers.Accept = "*/*";
            opts.headers = headers;
        }
        return opts;
    }

    #! Returns the text of a response
    private string getResponseText(string scheme, string location, *hash<auto> opts, hash<auto> resp) {
        if (bound_client) {
            # the response is a file, whose octets are decoded as those of an HTTP location; the client can come from
            # another Program, so the module is loaded here
            load_module("HttpClientIo");
            string assumed = opts.encoding ?? bound_rest.getAssumedEncoding();
            resp = call_static_method("HttpClientIo::HttpClientStreamHandle", "decodeResponseText", resp, assumed,
                "keep");
            return AbstractFileLocationHandler::checkTextEncoding(HttpIoSupport::getStringBody(resp, assumed),
                opts.encoding_errors, AbstractFileLocationHandler::getRequestedLocation(scheme, location));
        }
        auto val = resp.body;
        if (!exists val) {
            return "";
        }
        string desc = AbstractFileLocationHandler::getRequestedLocation(scheme, location);
        if (val.typeCode() == NT_STRING) {
            return AbstractFileLocationHandler::checkTextEncoding(val, opts.encoding_errors, desc);
        }
        if (!val.strp()) {
            throw "REST-DATA-ERROR", sprintf("%s returned data of type %y; expecting \"string\"", desc,
                val.fullType());
        }
        return AbstractFileLocationHandler::checkTextEncoding(val.toString(), opts.encoding_errors, desc);
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @throw REST-DATA-ERROR the response to a \c rest(s):// location was deserialized to a data type that cannot be
        converted to a binary; a handler bound to a client returns the response as received

        @note This method can throw any exception related to making a REST call as well
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        return getBinaryBody(scheme, location, request(scheme, location, opts, "GET").body);
    }

    #! Returns the data of a response's body
    private binary getBinaryBody(string scheme, string location, auto val) {
        if (!exists val) {
            return binary();
        }
        if (val.typeCode() == NT_BINARY) {
            return val;
        }
        if (!val.strp()) {
            throw "REST-DATA-ERROR", sprintf("%s returned data of type %y; expecting \"binary\" or \"string\"",
                AbstractFileLocationHandler::getRequestedLocation(scheme, location), val.fullType());
        }
        return val.toString().toBinary();
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** The poller's output is the response body before deserialization: the octets received, after any content
        encoding is decoded; error responses are returned like any other response

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data
    */
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        return new RestIoBodyPollOperation(startRequest(scheme, location, opts, "GET"));
    }

    #! Retrieves a resource and its metadata from the given location
    /** The request is made with the REST client's request processing (authentication and token refresh); the
        data is the response body before deserialization.  An HTTP error status raises
        \c HTTP-CLIENT-RECEIVE-ERROR, as for \c http:// locations, unless the \c error_passthru option is enabled.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the resource's data and metadata

        @note This method can throw any exception related to making a REST call

        @since FileLocationHandler 3.0
    */
    private hash<FileResourceResult> getResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> resp = request(scheme, location, opts, getReadMethod(opts));
        return FileLocationHandlerHttp::getIoResourceResult(getResourceRequestedLocation(scheme, location),
            resp + {"body": resp.response_body_raw});
    }

    #! Retrieves an I/O poller to retrieve a resource and its metadata from the given location
    /** The poller uses the REST client's asynchronous request processing and reports the same result and errors
        as @ref getResourceImpl() without blocking

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        RestIoRequestPollOperation op = startRequest(scheme, location, opts, getReadMethod(opts));
        *string requested_location = getResourceRequestedLocation(scheme, location);
        bool error_passthru = op.getErrorPassthru();
        return new FileResourcePollOperation(op, hash<FileResourceResult> sub (auto output) {
            if (!error_passthru) {
                RestIoSupport::checkResponse(output);
            }
            return FileLocationHandlerHttp::getIoResourceResult(requested_location,
                output + {"body": output.response_body_raw});
        });
    }

    #! Returns the requested location of a resource, or @ref nothing for a bound handler
    /** For a bound handler the location is a path that the client prepares with its connection and base paths, so
        the requested location is the URL of the first request made; see
        @ref FileLocationHandlerHttp::getIoResourceResult()
    */
    private *string getResourceRequestedLocation(string scheme, string location) {
        return bound_client ? NOTHING : AbstractFileLocationHandler::getRequestedLocation(scheme, location);
    }

    #! Returns the read method
    private static string getReadMethod(*hash<auto> opts) {
        return opts.method ? opts.method.upr() : "GET";
    }

    #! Returns a stream reader for the file's data at the given location
    /** The request is that of @ref getTextFileImpl(); the text is read from the server as the reader is read, as
        with @ref getBinaryStreamImpl()

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @note This method can throw any exception related to making a REST call as well
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        *hash<auto> text_opts = FileLocationHandlerRest::getTextOptions(opts);
        *hash<auto> response = openStream(scheme, location, text_opts);
        if (!response || response.hasKey("body")) {
            string text = response
                ? getResponseText(scheme, location, opts, response)
                : getTextFileImpl(scheme, location, opts);
            return new StreamReader(new BinaryInputStream(source: text.toBinary()), text.encoding(),
                opts.encoding_errors);
        }
        if (!response.decoded) {
            # the octets of a body that is not decoded are not text
            return new StreamReader(response.stream, opts.encoding, opts.encoding_errors);
        }
        return FileLocationHandlerHttp::getTextStreamReader(response.stream, response.headers,
            opts.encoding ?? response.assumed_encoding, opts.encoding, opts.encoding_errors);
    }

    #! Retrieves a binary file from the given location
    /** The response headers are received before this method returns, so an error response or a failed connection is
        raised here; the body is read from the network as the stream is read, and any content encoding is decoded.

        The whole response is received before this method returns if the client deserializes it as in
        @ref getBinaryFileImpl(): with the \c swagger option, and for a \c rest(s):// location if the content type is
        one of structured data, such as JSON.  A handler bound to a client gives the body as received.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved

        @throw REST-DATA-ERROR the response to a \c rest(s):// location was deserialized to a data type that cannot be
        converted to a binary

        @note This method can throw any exception related to making a REST call as well
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        *hash<auto> response = openStream(scheme, location, opts);
        if (response.stream) {
            return response.stream;
        }
        return new BinaryInputStream(source: response
            ? getBinaryBody(scheme, location, response.body)
            : getBinaryFileImpl(scheme, location, opts));
    }

    #! Makes a request and returns the stream of the response's body
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a hash with the following keys, or @ref nothing if the response has to be read as a whole: it is
        validated with a schema, or a client that a program made does not provide response streams
        - \c stream: the stream of the body
        - \c headers: the response headers
        - \c decoded: @ref True if the stream gives the decoded body
        - \c assumed_encoding: the encoding that the client assumes for text
        - \c body: only for structured data that the client deserializes, instead of the other keys: the
          deserialized data
    */
    private *hash<auto> openStream(string scheme, string location, *hash<auto> opts) {
        if (opts.swagger) {
            return;
        }
        hash<auto> req = getRequest(scheme, location, opts, "GET");
        if (!req.rest.hasCallableMethod("restDoRawRequestInputStream")) {
            return;
        }
        hash<auto> resp;
        *hash<auto> error_response;
        try {
            resp = req.rest.restDoRawRequestInputStream(req.method, req.path, NOTHING, opts.headers);
        } catch (hash<ExceptionInfo> ex) {
            # a client that does not pass errors through reports an error response with its response info
            if (!RestIoSupport::isErrorResponse(ex)) {
                HttpIoSupport::rethrowError(ex);
            }
            error_response = ex.arg;
        }
        if (error_response) {
            RestIoSupport::checkResponse(error_response);
        }
        Qore::InputStream stream = new RestIoInputStream(resp.stream);
        if (!req.error_passthru && (resp.info.status_code < 100 || resp.info.status_code >= 300)) {
            # the error body is read to be reported in the exception
            binary body;
            while (body.size() < HttpIoSupport::MaxErrorBodySize) {
                *binary b = stream.read(HttpIoSupport::MaxErrorBodySize - body.size());
                if (!b) {
                    break;
                }
                body += b;
            }
            RestIoSupport::checkResponse(resp.info + {"response_body_raw": body});
        }
        *string content_type = HttpIoSupport::getHeaderValue(resp.info.headers."content-type");
        if (!req.raw_response && resp.decoded && resp.info.status_code < 300
                && call_static_method(RestIoSupport::ClientClass, "isDeserializedContentType", content_type)) {
            binary body = binary();
            while (*binary b = stream.read(64 * 1024)) {
                body += b;
            }
            return {
                "body": body
                    ? call_static_method(RestIoSupport::ClientClass, "deserializeResponseBody", body,
                        resp.info.headers, req.rest.getAssumedEncoding())
                    : NOTHING,
            };
        }
        return {
            "stream": stream,
            "headers": resp.info.headers,
            "decoded": resp.decoded,
            "assumed_encoding": req.rest.getAssumedEncoding(),
        };
    }

    #! Writes data to a file at the given location
    /** The data is serialized according to the client's data serialization setting

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @note This method can throw any exception related to making a REST call
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        request(scheme, location, opts, "POST", contents);
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @throw STREAM-WRITE-ERROR an unbound \c rest(s):// location does not support writing to an output stream

        @note
        - Only a handler bound to a client supports this; an unbound \c rest(s):// location has no authenticated
          client to send to and throws \c STREAM-WRITE-ERROR, directing the caller to \c http(s):// instead
        - REST is request/response, so the data written is buffered and sent when the stream is closed;
          OutputStreamWrapper::close() must be called, and OutputStreamWrapper::waitForIo() rethrows any error
          raised by the request
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        if (!bound_client) {
            throw "STREAM-WRITE-ERROR", sprintf("%s:// locations do not support writing with an output stream; use "
                "http(s):// locations instead", scheme);
        }

        # the location is read in the background thread as the caller reads it: a floor of the URL parse mode does not
        # pass to a new thread
        UrlParseMode url_mode = get_url_parse_mode();
        return OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            # nothing is sent if the output stream is cancelled: the read raises an exception then (qore#9760)
            *binary content = (new StreamReader(is)).readBinary();
            call_with_url_parse_mode_floor(url_mode, sub () {
                writeFileImpl(scheme, location, content ?? binary(), opts);
            });
        });
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return (bound_client ? BoundLocationOpts : RestClientLocationOpts) + {
            "encoding_errors": EncodingErrorsOption,
        };
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return bound_client ? BoundLocationOpts : RestClientLocationOpts;
    }

    #! Makes a request and returns the response; the response status is checked unless errors are passed through
    private hash<auto> request(string scheme, string location, *hash<auto> opts, string default_method,
            *data body) {
        RestIoRequestPollOperation op = startRequest(scheme, location, opts, default_method, body);
        hash<auto> resp = HttpIoSupport::runSync(op, op.getTimeout());
        if (!op.getErrorPassthru()) {
            RestIoSupport::checkResponse(resp);
        }
        return resp;
    }

    #! Starts a request
    /** @throw UNIMPLEMENTED the handler is bound to an unsupported client
        @throw LOCATION-ERROR the location has no URI path; the \c headers option is not a hash
    */
    private RestIoRequestPollOperation startRequest(string scheme, string location, *hash<auto> opts,
            string default_method, *data body) {
        hash<auto> req = getRequest(scheme, location, opts, default_method);
        return new RestIoRequestPollOperation(req.rest, req.method, req.path, body, opts.headers, False,
            req.error_passthru, req.raw_response);
    }

    #! Returns the client and the request for a location
    /** @return a hash with the following keys:
        - \c rest: the client
        - \c method: the HTTP method
        - \c path: the encoded request path
        - \c error_passthru: if error responses are returned instead of raising an exception
        - \c raw_response: if the body of a successful response is returned as received, without deserialization

        @throw UNIMPLEMENTED the handler is bound to an unsupported client
        @throw LOCATION-ERROR the location has no URI path; the \c headers option is not a hash
    */
    private hash<auto> getRequest(string scheme, string location, *hash<auto> opts, string default_method) {
        if (exists opts.headers && opts.headers.typeCode() != NT_HASH) {
            throw "LOCATION-ERROR", sprintf("%s location: the headers option must be a hash; got type %y instead",
                scheme, opts.headers.type());
        }
        string method = opts.method ? opts.method.upr() : default_method;
        if (bound_client) {
            if (!bound_rest) {
                throw "UNIMPLEMENTED", sprintf("REST client class %y does not provide the asynchronous request API "
                    "required by this handler; expecting a RestClientIo or a RestClient object",
                    bound_client.className());
            }
            # the client already targets the right host; the location is a URI path on it, and its headers cannot
            # change the target, the credentials, the framing or the method of the client's requests (qore#8931)
            HttpIoSupport::checkBoundHeaders(scheme, opts.headers);
            string path = HttpIoSupport::encodeRequestTarget(AbstractFileLocationHandler::getUriPath(location));
            # the client follows redirects with its own options
            # and the response is a file, whose content type says nothing about the API: it is not deserialized
            return {
                "rest": bound_rest,
                "method": method,
                "path": path,
                "error_passthru": False,
                "raw_response": True,
            };
        }

        string url = (scheme == "rests" ? "https" : "http") + "://" + location;
        hash<UrlInfo> url_info = parse_url(url);
        if (!url_info.path) {
            throw "LOCATION-ERROR", sprintf("REST location %y missing URI path",
                mask_diagnostic_url(AbstractFileLocationHandler::removeUserInfo(url)));
        }
        # the request path is everything after the authority, including any query; the origin, the path and the user
        # information come from one reading of the URL (qore#8827)
        *hash<HttpUrlReading> r = get_http_url_reading(url);
        if (!r) {
            throw "LOCATION-ERROR", sprintf("REST location %y has no host",
                mask_diagnostic_url(AbstractFileLocationHandler::removeUserInfo(url)));
        }
        string path = HttpIoSupport::encodeRequestTarget(r.target);
        hash<auto> client_opts = opts - ("method", "error_passthru", "encoding_errors") + {
            "url": r.userinfo_origin,
            # the client follows redirects; the handler checks the response status itself
            "error_passthru": True,
            "allow_any_response": True,
        };
        object rest = RestIoSupport::createClient(client_opts);
        return {
            "rest": rest,
            "method": method,
            "path": path,
            # the value is read only as a boolean value (qore#8909)
            "error_passthru": exists opts.error_passthru
                && location_bool_option(url, "error_passthru", opts.error_passthru),
            "raw_response": False,
        };
    }
}

#! Supporting functions for REST requests made with \c RestClientIo
/** This module cannot declare a dependency on \c RestClientIo, which depends on this module; \c RestClientIo is
    loaded when a REST location is used, and its objects are used through the \c object type.

    @since FileLocationHandler 3.0
*/
class RestIoSupport {
    public {
        #! The module providing the REST client
        const ModuleName = "RestClientIo";

        #! The REST client class
        const ClientClass = "RestClientIo::RestClientIo";
    }

    #! Creates a REST client
    static object createClient(hash<auto> opts) {
        load_module(ModuleName);
        return create_object(ClientClass, opts);
    }

    #! Returns @ref True if the object provides the asynchronous request API of \c RestClientIo::RestClientIo
    static bool isAsyncClient(object client) {
        return client.hasCallableMethod("startPollRequest") && client.hasCallableMethod("startPollRawRequest");
    }

    #! Returns the asynchronous client to use for a bound handler, or @ref nothing if the client is not supported
    /** @param client a \c RestClientIo::RestClientIo object, used as-is, or a synchronous
        \c RestClient::RestClient object, for which a \c RestClientIo::RestClientIo object is created with its
        constructor options and connection path; that object masks with the URL path mask of the synchronous client
        through its masking method, so it keeps a reference to the synchronous client while it exists
        (qoretechnologies/qore#8810)
    */
    static *object getAsyncClient(object client) {
        if (RestIoSupport::isAsyncClient(client)) {
            return client;
        }
        if (!client.hasCallableMethod("getConstructorOptions") || !client.hasCallableMethod("getConnectionPath")) {
            return;
        }
        # the asynchronous client masks as the synchronous client does, from before it sends a request (qore#8810)
        hash<auto> opts = client.getConstructorOptions() + {"url_path_mask_source": client};
        # the client of restricted calling code holds the logger in a RestrictedLogger, as the calling code could not
        # be given the logger itself (the calling code decides, not this library code)
        if (opts.logger) {
            # the Logger module is required by the client's module, which this module loads when it is used
            load_module("Logger");
            opts.logger = call_static_method("Logger::LoggerWrapper", "getLoggerForCaller", opts.logger, NOTHING);
        }
        object rest = RestIoSupport::createClient(opts);
        rest.setConnectionPath(client.getConnectionPath());
        return rest;
    }

    #! Returns the origin (scheme, host, and port) of a URL, without user information
    static string getOrigin(string url) {
        # the origin of the reading of parse_url(), which gives the server: the text before the path is not the
        # authority where the reading takes user information past it (ex: a raw '/' in a password) (qore#9640)
        # a URL that the reading refuses or that has no host (ex: the client was made in a less strict URL parse mode
        # than the one in effect here) gives no text of it: the text before the path can hold a password that
        # another reading takes for user information (qore#9640); a URL without a scheme gives no origin either
        if (url =~ /^[a-zA-Z][a-zA-Z0-9+.-]*:\/\//) {
            try {
                *hash<HttpUrlReading> r = get_http_url_reading(url);
                if (r) {
                    return r.origin;
                }
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        return "<masked>";
    }

    #! Returns @ref True if an exception of the client reports an error response, whose information is its argument
    static bool isErrorResponse(hash<ExceptionInfo> ex) {
        return ex.err == "REST-RESPONSE-ERROR" && ex.arg.typeCode() == NT_HASH && ex.arg.status_code.intp();
    }

    #! Raises \c HTTP-CLIENT-RECEIVE-ERROR if a REST response has an error status
    /** @throw HTTP-CLIENT-RECEIVE-ERROR the response has an error status
    */
    static checkResponse(hash<auto> resp) {
        HttpIoSupport::checkResponse(resp + {"body": resp.response_body_raw ?? resp.body});
    }
}

#! The stream of the body of a REST response; its errors are reported as those of the other HTTP-based locations
/** @since FileLocationHandler 3.25
*/
class RestIoInputStream inherits Qore::InputStream {
    private {
        #! The stream of the client
        Qore::InputStream stream;
    }

    #! Creates the object
    constructor(Qore::InputStream stream) {
        self.stream = stream;
    }

    #! Reads data from the stream
    /** @param limit the maximum number of bytes to read

        @return the data read, or @ref nothing at the end of the stream

        @throw SOCKET-TIMEOUT no data was received within the I/O timeout
    */
    *binary read(int limit) {
        try {
            return stream.read(limit);
        } catch (hash<ExceptionInfo> ex) {
            HttpIoSupport::rethrowError(ex);
        }
    }

    #! Returns the next byte without reading it, or -1 at the end of the stream
    /** @throw SOCKET-TIMEOUT no data was received within the I/O timeout
    */
    int peek() {
        try {
            return stream.peek();
        } catch (hash<ExceptionInfo> ex) {
            HttpIoSupport::rethrowError(ex);
        }
    }
}

#! A non-blocking REST request that follows and reports redirects
/** The request is made with the REST client's request processing (authentication and token refresh, body
    serialization, and its connection path); the client follows redirects with its \c max_redirects and
    \c redirect_passthru options, sending the headers of the first request to its origin only.  The output is the
    \c RestClient::RestResponseInfo hash of the final response with the \c effective_url and \c redirects keys.

    @since FileLocationHandler 3.0
*/
class RestIoRequestPollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        #! The client
        object rest;
        #! The request operation
        object op;
        #! The origin of the request
        string origin;
        #! The method of the request
        string method;
        #! If error responses are returned instead of raising an exception
        bool error_passthru;
        #! The output
        *hash<auto> output;
        #! True once aborted
        bool aborted;
        #! Serializes the caller and an async I/O controller worker
        Mutex m();
    }

    #! Creates the operation and prepares the request
    /** @param rest the \c RestClientIo::RestClientIo client
        @param method the request method
        @param path the encoded request path
        @param body the request body, if any; serialized according to the client's data serialization setting
        @param hdr request headers, if any
        @param raw if @ref True, the body is sent as-is
        @param error_passthru if @ref True, error responses are returned by the handler instead of raising an
        exception
        @param raw_response if @ref True, the body of a successful response is returned as received, without
        deserialization
    */
    constructor(object rest, string method, string path, auto body, *hash<auto> hdr, bool raw,
            bool error_passthru = False, bool raw_response = False) {
        self.rest = rest;
        self.method = method;
        self.error_passthru = error_passthru;
        origin = RestIoSupport::getOrigin(rest.getUrl());
        *hash<auto> call_opts = raw_response ? {"raw_response": True} : NOTHING;
        op = raw || !exists body
            ? rest.startPollRawRequestWithOptions(method, path, body, hdr, call_opts)
            : rest.startPollRequestWithOptions(method, path, body, hdr, call_opts);
    }

    #! Returns @ref True if error responses are returned instead of raising an exception
    bool getErrorPassthru() {
        return error_passthru;
    }

    #! Returns the I/O timeout of the client in milliseconds
    int getTimeout() {
        return rest.getTimeout();
    }

    #! Returns the goal
    string getGoal() {
        return sprintf("REST %s %s%s", method, origin, op.getPath());
    }

    #! Returns the state
    string getState() {
        AutoLock al(m);
        return exists output ? "complete" : (aborted ? "aborted" : op.getState());
    }

    #! Returns @ref True once the output is available
    bool goalReached() {
        AutoLock al(m);
        return exists output;
    }

    #! Returns the output, or @ref nothing if the request is not complete
    auto getOutput() {
        AutoLock al(m);
        return output;
    }

    #! Continues the request
    /** @return a poll hash while the request needs more I/O, @ref nothing once the output is available

        @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED the maximum number of redirects was exceeded
        @throw HTTP-CLIENT-REDIRECT-ERROR a redirect cannot be followed
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL a redirect location has an unsupported scheme

        @note Other errors of the client are raised as well
    */
    *hash<SocketPollInfo> continuePoll() {
        AutoLock al(m);
        if (exists output || aborted) {
            return;
        }
        *hash<auto> resp;
        try {
            *hash<SocketPollInfo> info = op.continuePoll();
            if (info) {
                return info;
            }
            if (!op.goalReached()) {
                return;
            }
            resp = op.getOutput();
        } catch (hash<ExceptionInfo> ex) {
            # a client that does not pass errors through reports an error response with its response info
            if (!RestIoSupport::isErrorResponse(ex)) {
                aborted = True;
                HttpIoSupport::rethrowError(ex);
            }
            resp = ex.arg;
        }
        output = resp + {
            "effective_url": resp.effective_url ?? origin + (resp.request_path ?? op.getPath()),
            "redirects": resp.redirects ?? (),
        };
    }

    #! Aborts the request
    abort() {
        AutoLock al(m);
        if (!exists output) {
            aborted = True;
            op.abort();
        }
    }

    #! Aborts the request if it was canceled or failed in an async I/O controller
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (result.canceled || result.ex) {
            abort();
        }
    }
}

#! A poller returning the response body of a @ref RestIoRequestPollOperation before deserialization
/** @since FileLocationHandler 3.0
*/
class RestIoBodyPollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        #! The request
        RestIoRequestPollOperation op;
    }

    #! Creates the object
    constructor(RestIoRequestPollOperation op) {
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

    #! Returns the response body before deserialization, or @ref nothing if the request is not complete
    auto getOutput() {
        return op.getOutput().response_body_raw;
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

#! Wraps an HTTP poller so that the response body is always returned as the output
public class HttpPollWrapper inherits AbstractPollOperation<auto> {
    private {
        #! The HTTP poller to execute
        AbstractPollOperation op;
    }

    #! Creates the object wrapping the HTTP poller passed as an argument
    constructor(AbstractPollOperation op) {
        self.op = op;
    }

    #! Calls the corresponding method in the wrapped poller and returns the return value
    string getGoal() {
        return op.getGoal();
    }

    #! Calls the corresponding method in the wrapped poller and returns the return value
    string getState() {
        return op.getState();
    }

    #! Calls the corresponding method in the wrapped poller and returns the return value
    bool goalReached() {
        return op.goalReached();
    }

    #! Calls the corresponding method in the wrapped poller and returns the return value
    *hash<SocketPollInfo> continuePoll() {
        return op.continuePoll();
    }

    #! Returns the value of the \c "response-body" key in the wrapped HTTP poller's output data
    auto getOutput() {
        return op.getOutput()."response-body";
    }

    #! Aborts the current operation
    abort() {
        op.abort();
    }
}
}
