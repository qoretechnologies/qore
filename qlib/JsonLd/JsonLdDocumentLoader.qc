# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file JsonLdDocumentLoader.qc @brief JSON-LD document loader implementations

/*  JsonLdDocumentLoader.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %JsonLd namespace holds all public definitions in the %JsonLd module
public namespace JsonLd {

#! Abstract base class for JSON-LD document loaders
/** @since json 1.12
*/
public class AbstractJsonLdDocumentLoader {
    #! Loads a JSON-LD document from the given URL
    /** @param url the URL to load
        @param opts optional load options
        @return the loaded document

        @throw JSON-LD-ERROR if loading fails

        @since json 1.12
    */
    abstract hash<JsonLdRemoteDocument> loadDocument(string url, *hash<JsonLdLoadDocumentOptions> opts);
}

#! HTTP-based JSON-LD document loader
/** Loads documents via HTTP(S) with proper content negotiation for JSON-LD; the requests are sent with an
    @ref httpclientiointro "HttpClientIo" connection manager owned by the loader, so
    connections are reused across documents.

    Up to @ref MaxRedirects redirects are followed; the \c documentUrl of the loaded document is the URL of the
    retrieved resource, except that a \c 303 \c "See Other" redirect does not change it (JSON-LD 1.1 API section
    9.4.1).

    @since json 1.12
*/
public class HttpJsonLdDocumentLoader inherits AbstractJsonLdDocumentLoader {
    public {
        #! Maximum number of HTTP redirects to follow
        const MaxRedirects = 10;
    }

    private {
        #! The connection manager for the HTTP requests
        HttpClientIo::HttpClientConnectionManager mgr;

        #! Read timeout
        timeout readTimeout;
    }

    #! Creates a new HTTP document loader
    /** @param opts optional options for the
        @ref httpclientiointro "HttpClientIo" connection manager (ex: TLS and proxy options);
        the timeout and redirect options are set by this class
        @param connect_timeout connection timeout in ms (default 30000)
        @param read_timeout read timeout in ms (default 30000)
        @note The client creates its @ref HttpClientIo::HttpClientConnectionManager "connection manager" when it is
        constructed, so the code that constructs it must be allowed to create one: code restricted from the \c NETWORK
        functional domain is refused.  The client is caller-scoped: it has no @ref
        HttpClientIo::HttpClientCreatorProof "creator proof" (qore#7262, qore#7295), so trusted code that lends it to
        restricted code lends the connections of its manager to any target, as it created them.  To lend a client of a
        fixed target to restricted code, lend a connection object of the ConnectionProvider module, or a RestClientIo (that
        is not given a shared connection manager), WebSocketClient, JsonRpcClientIo, YamlRpcClientIo, McpClient or A2aClient client, whose managers stay bound to
        the target of the client for the borrower
    */
    constructor(*hash<HttpClientIo::HttpClientConnectionManagerOptions> opts, int connect_timeout = 30000,
            int read_timeout = 30000) {
        readTimeout = read_timeout;
        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts = opts
            ?? <HttpClientIo::HttpClientConnectionManagerOptions>{};
        mgr_opts.connect_timeout = connect_timeout;
        mgr_opts.request_timeout = read_timeout;
        mgr_opts.max_redirects = MaxRedirects;
        mgr_opts.redirect_passthru = False;
        mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }

    #! Loads a document from an HTTP(S) URL
    /** @param url the URL to load
        @param opts optional load options

        @return the loaded document

        @throw JSON-LD-ERROR if loading fails: the URL scheme is not \c http or \c https, the request fails, too
        many redirects, an error response, or the response is not valid JSON; a Link header with more than one
        JSON-LD context raises the \c "multiple context link headers" error
    */
    hash<JsonLdRemoteDocument> loadDocument(string url, *hash<JsonLdLoadDocumentOptions> opts) {
        if (url !~ /^https?:\/\//i) {
            # a URL that parse_url() refuses is not given in any form, as the credentials in it cannot be found
            # reliably (qore#8959)
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED, sprintf("unsupported URL scheme: %y; only \"http\" "
                "and \"https\" URLs are loaded", mask_diagnostic_url(url)));
        }

        # Build Accept header for content negotiation
        hash<auto> hdr = {
            "Accept": MimeTypeJsonLd + ", " + MimeTypeJson + ";q=0.9, */*;q=0.1",
        };
        # the URL is loaded only if both readings of a URL accept it and read the same host, port and user information,
        # so that the user information is sent to the host that both read: a relative reference resolved against a URL
        # with user information can give a URL whose text before its path gives another host, which parse_url()
        # refuses in every mode, and a URL that only the compatibility reading accepts (ex: a raw '/' in its password)
        # is refused here (qore#8827, qore#9640)
        if (!urlReadingsAgree(url)) {
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED, "the URL has an ambiguous authority: the strict "
                "reading of the URL and the reading of the URL parse mode in effect do not read the same host, port "
                "and user information");
        }
        # user information in the URL is sent as basic authentication
        hash<UrlInfo> url_info = parse_url(url);
        if (url_info.username.val()) {
            # the user information of a URL is percent-decoded (RFC 3986 section 3.2.1; qore#9200)
            hdr.Authorization = "Basic " + make_base64_string(sprintf("%s:%s",
                decode_url_userinfo(url_info.username), decode_url_userinfo(url_info.password, True) ?? ""));
        }

        hash<auto> resp;
        try {
            resp = mgr.request(url, "GET", get_http_request_target(url), hdr, NOTHING, readTimeout);
        } catch (hash<ExceptionInfo> ex) {
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                sprintf("HTTP request failed for %y: %s: %s", mask_diagnostic_url(url), ex.err, ex.desc));
        }

        # the URL of the retrieved resource; a 303 "See Other" redirect does not change the document URL
        string retrieved_url = resp.effective_url ?? url;
        string document_url = url;
        foreach hash<auto> redirect in (resp.redirects) {
            if (redirect.status_code != 303) {
                document_url = redirect.target_url;
            }
        }

        int status_code = resp.status_code;
        if (status_code < 200 || status_code >= 300) {
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                sprintf("HTTP %d loading %y", status_code, mask_diagnostic_url(retrieved_url)));
        }

        string content_type = resp.headers."content-type" ?? MimeTypeJson;
        # Strip parameters from content type for comparison
        string base_content_type = (content_type =~ x/^([^;]+)/)[0] ?? content_type;
        base_content_type = trim(base_content_type);

        auto document;
        *data body = resp.body;
        try {
            document = parse_json(body.typeCode() == NT_BINARY ? body.toString("UTF-8") : body ?? "",
                json_peer_parse_options());
        } catch (hash<ExceptionInfo> ex) {
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                sprintf("failed to parse JSON from %y: %s: %s", mask_diagnostic_url(retrieved_url), ex.err, ex.desc));
        }

        # Check for Link header with context; a relative reference is resolved against the retrieved resource
        *string context_url;
        if (base_content_type != MimeTypeJsonLd) {
            context_url = parseLinkHeader(resp.headers, retrieved_url);
        }

        # Extract profile from content type
        *string profile;
        *list<string> ct_match = (content_type =~ x/profile="?([^";]+)"?/);
        if (ct_match) {
            profile = ct_match[0];
        }

        return <JsonLdRemoteDocument>{
            "documentUrl": document_url,
            "document": document,
            "contextUrl": context_url,
            "contentType": base_content_type,
            "profile": profile,
        };
    }

    #! Parses Link headers for JSON-LD context references
    /** @param headers the response headers with lower-case names
        @param url the URL of the retrieved resource, against which relative references are resolved

        @return the context URL or @ref nothing if there is none
    */
    private *string parseLinkHeader(*hash<auto> headers, string url) {
        *softlist<string> link_values = headers.link;
        if (!link_values) {
            return NOTHING;
        }
        # multiple Link header fields are equivalent to one field with the values separated by commas
        string link_header = link_values.join(",");

        # Parse Link header for rel="http://www.w3.org/ns/json-ld#context"
        list<string> links = link_header.split(",");
        *string context_url;
        int context_count = 0;

        foreach string link in (links) {
            link = trim(link);
            if (link =~ /rel="http:\/\/www\.w3\.org\/ns\/json-ld#context"/) {
                *list<string> url_match = (link =~ x/<([^>]+)>/);
                if (url_match) {
                    ++context_count;
                    if (context_count > 1) {
                        throwJsonLdError(JSONLD_ERR_MULTIPLE_CONTEXT_LINK_HEADERS,
                            sprintf("multiple context Link headers found for %y", mask_diagnostic_url(url)));
                    }
                    string raw_context_url = url_match[0];
                    context_url = raw_context_url;
                    if (!isAbsoluteIri(context_url)) {
                        context_url = resolveIri(url, context_url);
                    }
                    if (context_url =~ /^[A-Za-z][A-Za-z0-9+.-]*:\/\//) {
                        hash<UrlInfo> ctx_info;
                        try {
                            ctx_info = parse_url(context_url);
                        } catch (hash<ExceptionInfo> ex) {
                            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                                sprintf("invalid Link header context URL: %s", ex.desc));
                        }
                        if ((isAbsoluteIri(raw_context_url) || raw_context_url =~ /^\/\//)
                                && (exists ctx_info.username || exists ctx_info.password)) {
                            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                                "Link header context URL must not contain user information");
                        }
                        # see urlReadingsAgree() (qore#8827)
                        if (!urlReadingsAgree(context_url)) {
                            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                                "Link header context URL has an ambiguous authority: the strict reading of the URL "
                                "and the reading of the URL parse mode in effect do not read the same host, port and "
                                "user information");
                        }
                    }
                }
            }
        }

        return context_url;
    }
}

#! File-based JSON-LD document loader
/** Loads documents from the local filesystem.

    @since json 1.12
*/
public class FileJsonLdDocumentLoader inherits AbstractJsonLdDocumentLoader {
    #! Loads a document from a file path or file:// URL
    /** @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also when
        the object was lent to it (see @ref sandbox_caller_domains,
        <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
    */
    hash<JsonLdRemoteDocument> loadDocument(string url, *hash<JsonLdLoadDocumentOptions> opts) {
        bool is_file_url = url =~ /^file:\/\//;
        string file_path = is_file_url ? substr(url, 7) : url;

        # the URL may come from a document's content, through other library code (qore#6980);
        # plain local paths keep '&', ';', '#' as filename characters unless derived from a file:// URL
        string safe_path = is_file_url ? mask_diagnostic_url(file_path) : file_path;
        check_caller_file_access(sprintf("the JSON-LD document %y", safe_path));
        string body;
        try {
            body = ReadOnlyFile::readTextFile(file_path);
        } catch (hash<ExceptionInfo> ex) {
            string desc = safe_path != file_path ? replace(ex.desc, file_path, safe_path) : ex.desc;
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                sprintf("failed to read file %y: %s: %s", safe_path, ex.err, desc));
        }

        auto document;
        try {
            document = parse_json(body);
        } catch (hash<ExceptionInfo> ex) {
            throwJsonLdError(JSONLD_ERR_LOADING_DOCUMENT_FAILED,
                sprintf("failed to parse JSON from file %y: %s: %s", safe_path, ex.err, ex.desc));
        }

        return <JsonLdRemoteDocument>{
            "documentUrl": url,
            "document": document,
            "contentType": MimeTypeJsonLd,
        };
    }
}

#! Caching document loader that wraps another loader
/** Adds thread-safe caching to any document loader.

    @since json 1.12
*/
public class CachingJsonLdDocumentLoader inherits AbstractJsonLdDocumentLoader {
    private {
        #! Underlying loader
        AbstractJsonLdDocumentLoader loader;

        #! Context cache
        JsonLdContextCache cache;
    }

    #! Creates a caching loader wrapping the given loader
    /** @param loader the underlying document loader
        @param cache the context cache to use
    */
    constructor(AbstractJsonLdDocumentLoader loader, JsonLdContextCache cache) {
        self.loader = loader;
        self.cache = cache;
    }

    #! Loads a document, checking cache first
    hash<JsonLdRemoteDocument> loadDocument(string url, *hash<JsonLdLoadDocumentOptions> opts) {
        *auto cached = cache.get(url);
        if (exists cached && cached.typeCode() == NT_HASH) {
            return cast<hash<JsonLdRemoteDocument>>(cached);
        }

        hash<JsonLdRemoteDocument> doc = loader.loadDocument(url, opts);
        cache.set(url, doc);
        return doc;
    }
}

} # namespace JsonLd
