# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GeminiDataProvider module definition

/* GeminiDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GeminiDataProvider module
public namespace GeminiDataProvider {

#! Accept a bare resource ID or a name qualified with its own collection.
string sub geminiResourceId(string collection, string name) {
    string prefix = collection + "/";
    string id = name.startsWith(prefix) ? name.substr(prefix.size()) : name;
    if (!id || id == "." || id == ".." || id =~ /[\s\/\\?#%:]/) {
        throw "INVALID-REQUEST", "Expected a single Gemini resource ID in " + collection;
    }
    return id;
}

#! The Gemini data provider common base class
public class GeminiDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "Gemini API key",
                "short_desc": "The API key required to communicate with Google Gemini servers",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API key required to communicate with Google Gemini servers",
                "sensitive": True,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(new Type("RestClientIo::RestClientIo"), NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "The RestClientIo object to use for API calls",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the GeminiRestClientIo constructor; only used if a REST client object is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };

        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;
    }

    private {
        #! The REST client object for API calls
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object from the REST client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }

        if (!rest) {
            if (!copts.apikey) {
                throw "CONSTRUCTOR-ERROR", "missing 'apikey' argument for Gemini API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "apikey": copts.apikey,
            };
            rest = new GeminiRestClient::GeminiRestClientIo(opts);
        }
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "models": True,
            "files": True,
            "cached_contents": True,
            "file_search_stores": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "models": return getReferenceModels();
            case "files": return getReferenceFiles();
            case "cached_contents": return getReferenceCachedContents();
            case "file_search_stores": return getReferenceFileSearchStores();
        }
    }

    #! Returns available models
    private *list<hash<AllowedValueInfo>> getReferenceModels() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> model in (doRestCommand("GET", "models").body."models") {
            string desc = model.description ?? model.displayName ?? model.name;
            rv += <AllowedValueInfo>{
                "display_name": model.displayName ?? model.name,
                "short_desc": desc,
                "desc": desc,
                "value": model.name =~ /^models\// ? model.name.substr(7) : model.name,
            };
        }
        return rv;
    }

    #! Returns available files
    private *list<hash<AllowedValueInfo>> getReferenceFiles() {
        list<hash<AllowedValueInfo>> rv;
        *list<auto> files = doRestCommand("GET", "files").body."files";
        foreach hash<auto> file in (files) {
            string name = file.name;
            string display = file.displayName ?? name;
            rv += <AllowedValueInfo>{
                "display_name": display,
                "short_desc": file.mimeType ?? display,
                "value": string(name),
            };
        }
        return rv;
    }

    #! Returns available cached contents
    private *list<hash<AllowedValueInfo>> getReferenceCachedContents() {
        list<hash<AllowedValueInfo>> rv;
        *list<auto> items = doRestCommand("GET", "cachedContents").body."cachedContents";
        foreach hash<auto> item in (items) {
            string name = item.name;
            string display = item.displayName ?? name;
            rv += <AllowedValueInfo>{
                "display_name": display,
                "short_desc": item.model ?? display,
                "value": string(name),
            };
        }
        return rv;
    }

    #! Returns available file search stores
    private *list<hash<AllowedValueInfo>> getReferenceFileSearchStores() {
        list<hash<AllowedValueInfo>> rv;
        *list<auto> stores = doRestCommand("GET", "fileSearchStores").body."fileSearchStores";
        foreach hash<auto> store in (stores) {
            string name = store.name;
            string short_name = name =~ /^fileSearchStores\// ? name.substr(17) : name;
            string display = store.displayName ?? short_name;
            rv += <AllowedValueInfo>{
                "display_name": display,
                "short_desc": display,
                "value": string(name),
            };
        }
        return rv;
    }

    #! Uploads a file using the Gemini resumable upload protocol and returns the file info
    /** @param display_name the display name for the file
        @param mime_type the MIME type of the file
        @param base64_content the file content as a base64-encoded string

        @return the file info hash from the Gemini API
    */
    private hash<auto> uploadFile(string display_name, string mime_type, string base64_content) {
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
        binary file_bytes = parse_base64_string(base64_content);
        int num_bytes = file_bytes.size();

        # Get default headers (includes API key)
        hash<auto> default_hdr = rest.getDefaultHeaders();

        HttpClientIo::HttpClientConnectionManager mgr = rest.getConnectionManager();
        # the limit of the client for response bodies; a shared connection manager doesn't have it
        int body_size_limit = rest.getMaxResponseBodySizeLimit();

        # Phase 1: Initiate resumable upload
        hash<auto> phase1_hdr = default_hdr + {
            "content-type": "application/json",
            "x-goog-upload-protocol": "resumable",
            "x-goog-upload-command": "start",
            "x-goog-upload-header-content-length": string(num_bytes),
            "x-goog-upload-header-content-type": mime_type,
        };
        string metadata = make_json({"file": {"display_name": display_name}});
        HttpClientIo::HttpClientStreamHandle stream1 = mgr.acquireStream(rest.getUrl());
        if (body_size_limit) {
            stream1.limitMaxResponseBodySize(body_size_limit);
        }
        hash<auto> phase1_resp = stream1.request("POST", "/upload/v1beta/files", phase1_hdr, metadata);
        if (phase1_resp.status_code != 200) {
            throw "UPLOAD-ERROR", sprintf("upload initiation failed with HTTP %d: %s",
                phase1_resp.status_code, phase1_resp.body);
        }

        # Get upload URL from response headers
        *string upload_url = phase1_resp.headers."x-goog-upload-url";
        if (!upload_url) {
            throw "UPLOAD-ERROR", "no X-Goog-Upload-URL in upload initiation response";
        }

        # Phase 2: Upload file bytes to the upload URL
        hash<auto> url_parts = parse_url(upload_url);
        string upload_path = url_parts.path;
        if (url_parts.query) {
            upload_path += "?" + url_parts.query;
        }
        hash<auto> phase2_hdr = default_hdr + {
            "content-length": string(num_bytes),
            "x-goog-upload-offset": "0",
            "x-goog-upload-command": "upload, finalize",
            "content-type": mime_type,
        };
        HttpClientIo::HttpClientStreamHandle stream2 = mgr.acquireStream(rest.getUrl());
        if (body_size_limit) {
            stream2.limitMaxResponseBodySize(body_size_limit);
        }
        hash<auto> phase2_resp = stream2.request("PUT", upload_path, phase2_hdr, file_bytes);
        if (phase2_resp.status_code != 200) {
            throw "UPLOAD-ERROR", sprintf("file upload failed with HTTP %d: %s",
                phase2_resp.status_code, phase2_resp.body);
        }

        # Parse JSON response
        hash<auto> result = parse_json(phase2_resp.body, json_peer_parse_options());
        return result."file" ?? result;
    }

    #! Builds a model-qualified API path
    /** @param model the model name (e.g., "gemini-3.5-flash-lite")
        @param action the action name (e.g., "generateContent")

        @return the full path (e.g., "models/gemini-3.5-flash-lite:generateContent")
    */
    static string buildModelPath(string model, string action) {
        return "models/" + geminiResourceId("models", model) + ":" + action;
    }

    #! Makes a REST call and returns the response; handles rate limit responses and retries
    private hash<auto> doRestCommand(string method, string path, auto body = NOTHING, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y body: %s", method, http_mask_url(path), http_get_value_summary(body));
                }
                switch (method) {
                    case "GET": return rest.restGet(path, hdr);
                    case "POST": return rest.restPost(path, body, hdr);
                    case "PUT": return rest.restPut(path, body, hdr);
                    case "PATCH": return rest.restPatch(path, body, hdr);
                    case "DELETE": return rest.restDel(path, body, hdr);
                    default: return rest.restDoRequest(method, path, body, hdr);
                }
            } catch (hash<ExceptionInfo> ex) {
                # Counting tokens is a read. Repeating an embedding or generation can incur a second charge.
                bool read_only = method == "POST" && path.endsWith(":countTokens");
                if (retry(ex, \retries, method, read_only)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the Gemini API error message if available
    /** Gemini uses the standard Google Cloud \c google.rpc error envelope:
        \c {"error": {"code": &lt;int&gt;, "message": "&lt;prose&gt;", "status": "&lt;UPPER_SNAKE&gt;", "details": [ ... ]}}.
        \c details is a list of typed entries such as \c BadRequest.fieldViolations[] (field-level
        violations), \c ErrorInfo (reason/domain/metadata, e.g. \c API_KEY_INVALID), \c QuotaFailure,
        and \c LocalizedMessage.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        if (arg.body.typeCode() != NT_HASH || arg.body.error.typeCode() != NT_HASH) {
            return desc;
        }
        auto err = arg.body.error;
        *string message = DataProvider::DataProviderErrorUtil::firstStringAt(err, ("message",));
        *string status = DataProvider::DataProviderErrorUtil::firstStringAt(err, ("status",));

        string primary;
        if (message.val() && status.val()) {
            primary = sprintf("%s (status: %s)", message, status);
        } else if (message.val()) {
            primary = message;
        } else if (status.val()) {
            primary = status;
        }
        if (!primary.val()) {
            return desc;
        }
        if (err.code.typeCode() == NT_INT && err.code != arg.status_code) {
            primary = sprintf("%s (code: %d)", primary, err.code);
        }
        desc += ": " + primary;

        *string details_str = formatGoogleDetails(err.details);
        if (details_str.val()) {
            desc += " " + details_str;
        }
        return desc;
    }

    #! Renders the Google Cloud \c google.rpc.* typed \c details[] list into a compact string
    private *string formatGoogleDetails(auto details) {
        if (details.typeCode() != NT_LIST || !details) {
            return NOTHING;
        }
        list<string> parts = ();
        foreach auto d in (details) {
            if (d.typeCode() != NT_HASH) {
                continue;
            }
            *string atype = d."@type".typeCode() == NT_STRING ? d."@type" : NOTHING;
            if (atype.val() && atype =~ /BadRequest/i && d.fieldViolations.typeCode() == NT_LIST) {
                foreach auto fv in (d.fieldViolations) {
                    if (fv.typeCode() != NT_HASH) {
                        continue;
                    }
                    *string f = DataProvider::DataProviderErrorUtil::firstStringAt(fv, ("field",));
                    *string fdesc = DataProvider::DataProviderErrorUtil::firstStringAt(fv, ("description",));
                    string part = f ?? "";
                    if (fdesc.val()) {
                        part = part.val() ? part + ": " + fdesc : fdesc;
                    }
                    if (part.val()) {
                        push parts, part;
                    }
                }
            } else if (atype.val() && atype =~ /ErrorInfo/i) {
                *string reason = DataProvider::DataProviderErrorUtil::firstStringAt(d, ("reason",));
                if (reason.val()) {
                    push parts, "reason: " + reason;
                }
            } else if (atype.val() && atype =~ /QuotaFailure/i && d.violations.typeCode() == NT_LIST) {
                foreach auto v in (d.violations) {
                    if (v.typeCode() != NT_HASH) {
                        continue;
                    }
                    *string s = DataProvider::DataProviderErrorUtil::firstStringAt(v, ("subject",));
                    *string vdesc = DataProvider::DataProviderErrorUtil::firstStringAt(v, ("description",));
                    string part = s ?? "";
                    if (vdesc.val()) {
                        part = part.val() ? part + ": " + vdesc : vdesc;
                    }
                    if (part.val()) {
                        push parts, "quota " + part;
                    }
                }
            }
            # LocalizedMessage and other @types: skipped (redundant with error.message)
        }
        return parts ? "[" + join("; ", parts) + "]" : NOTHING;
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(hash<ExceptionInfo> ex, reference<int> retries, string method,
            bool read_only = False) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex, read_only)) {
            return False;
        }
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        # Handle rate limit (429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            # Wait before retrying on rate limit
            int wait_ms = 1000 * retries;
            warn("Rate limit exceeded; retrying in %d ms", wait_ms);
            usleep(wait_ms * 1000);
            return True;
        }
        return False;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}
}
