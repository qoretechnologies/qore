# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FirecrawlParseDataProvider.qc Firecrawl parse action data provider

/*  FirecrawlParseDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FirecrawlDataProvider module
public namespace FirecrawlDataProvider {

#! Firecrawl parse action data provider
/** Sends a <tt>multipart/form-data</tt> POST to <tt>/parse</tt> with two parts:
    - <tt>file</tt> — the binary file content (with filename + MIME type)
    - <tt>options</tt> — a JSON-encoded object holding the parse options

    The provider handles base64→binary conversion of <tt>req.file.content</tt>,
    builds the multipart envelope with the Mime module, and invokes the connection
    manager directly so that the high-level REST encoding machinery does
    not interfere with the binary body.
*/
public class FirecrawlParseDataProvider inherits FirecrawlDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "parse",
            "desc": "Uploads a local document (PDF, DOCX, XLSX, HTML, etc.) and converts "
                "it to clean, LLM-ready data",
            "type": "FirecrawlParseDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! File extensions accepted by the Firecrawl /parse endpoint
        const SupportedExtensions = ("html", "htm", "pdf", "docx", "doc", "odt", "rtf",
            "xlsx", "xls");
    }

    #! Creates the object with a REST client
    constructor(*RestClientIo::RestClientIo rest) : FirecrawlDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "parse";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Uploads a local document (PDF, DOCX, XLSX, HTML, etc.) and converts it to "
            "clean, LLM-ready data";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new FirecrawlParseRequestDataType();
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return new FirecrawlParseResponseDataType();
    }

    #! Performs the parse request as a multipart upload
    /** @throw FIRECRAWL-UNSUPPORTED-FILE the file has no extension or an unsupported extension
        @throw PART-ERROR the filename or content type of the file contains a NUL, CR or LF character
        @throw FIRECRAWL-API-ERROR the Firecrawl API returned an error response
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # secret URL path segments of the client are masked in every exception that leaves this method, which sends
        # its request through the connection manager rather than through the request methods of the client
        # (qore#8799)
        on_error {
            *hash<auto> mex = rest
                ? MaskingLoggerWrapper::maskHandledException($1, auto sub (hash<ExceptionInfo> ex) {
                    return rest.maskDiagnosticException(ex);
                })
                : NOTHING;
            if (exists mex) {
                # the exceptions chained to it are masked too (qoretechnologies/qore#8755)
                set_masked_chain(mex.next);
                rethrow mex.err, mex.desc, mex.arg;
            }
        }
        # Pull file out and treat the rest of req as the options JSON payload
        hash<auto> file = req.file;
        hash<auto> options = req - "file";
        # Drop NOTHING-valued option keys so the JSON body stays compact
        options = map {$1.key: $1.value}, options.pairIterator(), exists $1.value;

        string filename = file.name ?? "upload";
        *string ext = FirecrawlParseDataProvider::getExtension(filename);
        if (!ext.val() || !inlist(ext, SupportedExtensions)) {
            throw "FIRECRAWL-UNSUPPORTED-FILE",
                sprintf("file %y has unsupported extension %y; Firecrawl /parse supports: %y",
                    filename, ext ?? "(none)", SupportedExtensions);
        }
        string mime_type = (file.mime_type.val() && file.mime_type != "auto")
            ? file.mime_type
            : get_mime_type_from_ext(filename, MimeTypeOctetStream);
        binary content = file.content.typeCode() == NT_BINARY
            ? file.content
            : binary(parse_base64_string(file.content));

        # the part headers are written by the Mime module, which refuses a filename or content type with a NUL, CR
        # or LF character (PART-ERROR) and escapes the filename, so they cannot add a part header or a parameter,
        # also when the filename ends with a supported extension (qore#9094)
        Mime::MultiPartFormDataMessage msg();
        msg.addPart(content, "file", filename, mime_type);
        if (options) {
            msg.addPart(binary(make_json(options)), "options", {"Content-Type": MimeTypeJson});
        }
        hash<MessageInfo> mh = msg.getMsgAndHeaders();
        binary body = mh.body;

        # Lower-case the default headers (Authorization etc.) and override Content-Type
        hash<auto> hdr = map {$1.key.lwr(): $1.value}, rest.getDefaultHeaders().pairIterator();
        hdr."content-type" = mh.hdr."Content-Type";
        hdr."accept" = MimeTypeJson;

        # Build path with API base prefix (typically "/v2")
        *string base = rest.getConnectionPath();
        string full_path;
        if (base.val() && base != "/") {
            base =~ s/\/+$//;
            if (base !~ /^\//) {
                base = "/" + base;
            }
            full_path = base + "/parse";
        } else {
            full_path = "/parse";
        }

        int retries = 0;
        while (True) {
            try {
                # the names that the client declared sensitive are given with the request, as the manager can be
                # shared with other clients
                hash<auto> raw = rest.getConnectionManager().request(rest.getUrl(),
                    "POST", full_path, hdr, body, NOTHING, True,
                    rest.limitRequestOptions(<HttpClientIo::HttpClientRequestOptions>{
                        "sensitive_headers": rest.getSensitiveHeaders(),
                    }));
                int status = raw.status_code;
                *hash<auto> parsed;
                if (raw.body.typeCode() == NT_STRING && raw.body.val()) {
                    try {
                        parsed = parse_json(raw.body, json_peer_parse_options());
                    } catch (hash<ExceptionInfo> ex) {
                        # leave parsed as NOTHING; fall through to error or raw return
                    }
                }
                if (status >= 400) {
                    *string formatted = formatFirecrawlBody(parsed);
                    string desc = sprintf("HTTP %d from POST %s", status, full_path);
                    if (formatted.val()) {
                        desc += ": " + formatted;
                    }
                    throw "FIRECRAWL-API-ERROR", desc, parsed ?? raw.body;
                }
                checkResponse(parsed);
                return parsed ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retry(ex, \retries, "POST")) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Returns the extension of the last component of a filename in lower case
    /** @param filename the filename; nothing is trimmed from it, so a filename that ends with a line break or a
        space has no supported extension (a line break elsewhere in it is refused by the Mime module when the part
        is built)

        @return the lower-case text after the last \c "." of the last component of the filename (after the last
        \c "/" or <tt>\\</tt>), or @ref NOTHING if the component has no \c "." or ends with one; no character is
        trimmed or removed, so that the extension checked is the one of the filename sent
    */
    static *string getExtension(string filename) {
        *string ext = (filename =~ x/\.([^.\/\\]+)\z/)[0];
        return ext ? ext.lwr() : NOTHING;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace FirecrawlDataProvider
