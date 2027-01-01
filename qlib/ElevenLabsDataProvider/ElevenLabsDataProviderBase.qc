# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ElevenLabsDataProvider module definition

/* ElevenLabsDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ElevenLabsDataProvider module
public namespace ElevenLabsDataProvider {
#! The ElevenLabs data provider common base class
public class ElevenLabsDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "apikey": <DataProviderOptionInfo>{
                "display_name": "ElevenLabs API key",
                "short_desc": "The API key required to communicate with ElevenLabs servers",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API key required to communicate with ElevenLabs servers",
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
                "desc": "Options to the ElevenLabsRestClientIo constructor; only used if a REST client object is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "region": <DataProviderOptionInfo>{
                "display_name": "Region",
                "short_desc": "The API region to use",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The API region to use; `us` (default) uses the global endpoint, `eu` uses the EU data "
                    "residency endpoint",
                "default_value": "us",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "US (Global)",
                        "value": "us",
                        "desc": "Use the global API endpoint",
                    },
                    <AllowedValueInfo>{
                        "display_name": "EU",
                        "value": "eu",
                        "desc": "Use the EU data residency endpoint",
                    },
                ),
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
                throw "CONSTRUCTOR-ERROR", "missing 'apikey' argument for ElevenLabs API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "apikey": copts.apikey,
                "region": copts.region,
            };
            rest = new ElevenLabsRestClient::ElevenLabsRestClientIo(opts);
        }
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "voices": True,
            "models": True,
            "dubbing": True,
            "history": True,
            "pronunciation_dictionaries": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "voices": return getReferenceVoices();
            case "models": return getReferenceModels();
            case "dubbing": return getReferenceDubbing();
            case "history": return getReferenceHistory();
            case "pronunciation_dictionaries": return getReferencePronunciationDictionaries();
        }
    }

    #! Returns available voices
    private *list<hash<AllowedValueInfo>> getReferenceVoices() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> voice in (doRestCommand("GET", "v2/voices").body."voices") {
            string desc = voice.description ?? sprintf("Voice category: %s", voice.category ?? "unknown");
            rv += <AllowedValueInfo>{
                "display_name": voice.name,
                "short_desc": desc,
                "desc": desc,
                "value": string(voice.voice_id),
            };
        }
        return rv;
    }

    #! Returns available models
    private *list<hash<AllowedValueInfo>> getReferenceModels() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> model in (doRestCommand("GET", "v1/models").body) {
            string desc = model.description ?? model.name;
            rv += <AllowedValueInfo>{
                "display_name": model.name,
                "short_desc": desc,
                "desc": desc,
                "value": string(model.model_id),
            };
        }
        return rv;
    }

    #! Returns available dubbing projects
    private *list<hash<AllowedValueInfo>> getReferenceDubbing() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> dub in (doRestCommand("GET", "v1/dubbing").body."dubs") {
            string display = dub.name ?? dub.dubbing_id;
            string desc = sprintf("Status: %s", dub.status ?? "unknown");
            rv += <AllowedValueInfo>{
                "display_name": display,
                "short_desc": desc,
                "desc": desc,
                "value": string(dub.dubbing_id),
            };
        }
        return rv;
    }

    #! Returns available history items
    private *list<hash<AllowedValueInfo>> getReferenceHistory() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> item in (doRestCommand("GET", "v1/history").body."history") {
            string display = item.text ?? item.history_item_id;
            if (display.size() > 60) {
                display = display.substr(0, 57) + "...";
            }
            string desc = sprintf("Voice: %s, State: %s", item.voice_name ?? "unknown",
                item.state ?? "unknown");
            rv += <AllowedValueInfo>{
                "display_name": display,
                "short_desc": desc,
                "desc": desc,
                "value": string(item.history_item_id),
            };
        }
        return rv;
    }

    #! Returns available pronunciation dictionaries
    private *list<hash<AllowedValueInfo>> getReferencePronunciationDictionaries() {
        list<hash<AllowedValueInfo>> rv;
        foreach hash<auto> dict in (
                doRestCommand("GET", "v1/pronunciation-dictionaries").body."pronunciation_dictionaries") {
            string desc = dict.description ?? dict.name;
            rv += <AllowedValueInfo>{
                "display_name": dict.name,
                "short_desc": desc,
                "desc": desc,
                "value": string(dict.id),
            };
        }
        return rv;
    }

    #! Processes a raw HTTP response; checks for errors and parses JSON bodies
    private hash<auto> processRawResponse(hash<auto> raw) {
        int status = raw.status_code;
        *string ct = raw.headers."content-type";
        auto body = raw.body;

        # Parse JSON bodies (binary or string)
        if (ct =~ /json/i || (body.typeCode() == NT_STRING && body =~ /^\s*[\[{]/)) {
            if (body.typeCode() == NT_BINARY) {
                body = parse_json(binary_to_string(body), json_peer_parse_options());
            } else if (body.typeCode() == NT_STRING) {
                body = parse_json(body, json_peer_parse_options());
            }
        }

        # Check for HTTP errors
        if (status >= 400) {
            *string detail = formatApiDetail(body);
            string msg = detail ?? sprintf("API error %d: %y", status, body);
            throw "ELEVENLABS-API-ERROR", msg, {"status_code": status, "body": body};
        }

        return {
            "body": body,
            "content-type": ct,
            "status_code": status,
            "headers": raw.headers,
        };
    }

    #! Sends a multipart/form-data POST request for endpoints that accept binary file uploads
    /** @param path the API endpoint path
        @param fields a hash of field names to values; binary values are sent as file parts, all others as form fields
        @param filename the filename to use for binary file parts (default: \c "audio.mp3")

        @return a hash with \c body and other response info

        @throw PART-ERROR a field name or the filename contains a NUL, CR or LF character
    */
    private hash<auto> doMultipartPost(string path, hash<auto> fields, string filename = "audio.mp3") {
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
        # the part headers are written by the Mime module, which refuses a field name or filename with a NUL, CR or
        # LF character (PART-ERROR) and escapes them, so they cannot add a part header or a parameter (qore#9094)
        Mime::MultiPartFormDataMessage mpmsg();
        foreach hash<auto> field in (fields.pairIterator()) {
            if (!exists field.value) {
                continue;
            }
            if (field.value.typeCode() == NT_HASH) {
                # Serialize hash fields as JSON
                mpmsg.addPart(binary(make_json(field.value)), field.key, {"Content-Type": MimeTypeJson});
            } else if (field.value.typeCode() == NT_BINARY) {
                mpmsg.addPart(field.value, field.key, filename, MimeTypeOctetStream);
            } else if (field.value.typeCode() == NT_LIST) {
                # Send list of binary files; the field name is repeated for each file
                foreach auto item in (field.value) {
                    if (item.typeCode() == NT_BINARY) {
                        mpmsg.addRepeatedPart(<FormDataMessageInfo>{
                            "name": field.key,
                            "filename": sprintf("file%d", $#),
                            "hdr": {"Content-Type": MimeTypeOctetStream},
                            "body": item,
                        });
                    }
                }
            } else {
                mpmsg.addPart(string(field.value), field.key);
            }
        }
        hash<MessageInfo> mh = mpmsg.getMsgAndHeaders();
        binary msg = mh.body;

        # Build headers from rest client defaults + multipart content type; normalize to lowercase
        # for HTTP/2 compatibility (getDefaultHeaders() returns mixed-case keys)
        hash<auto> hdr = map {$1.key.lwr(): $1.value}, rest.getDefaultHeaders().pairIterator();
        hdr."content-type" = mh.hdr."Content-Type";

        # Normalize path
        if (path[0] != "/") {
            path = "/" + path;
        }

        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST multipart POST %y body size: %d", http_mask_url(path), msg.size());
                }
                # the names that the client declared sensitive are given with the request, as the manager can be
                # shared with other clients
                hash<auto> raw = rest.getConnectionManager().request(rest.getUrl(), "POST", path,
                    hdr, msg, NOTHING, True,
                    rest.limitRequestOptions(<HttpClientIo::HttpClientRequestOptions>{
                        "sensitive_headers": rest.getSensitiveHeaders(),
                    }));
                return processRawResponse(raw);
            } catch (hash<ExceptionInfo> ex) {
                if (retry(ex, \retries, "POST")) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Sends a JSON POST and returns the raw binary response (for endpoints returning audio)
    /** @param path the API endpoint path
        @param body the request body (will be serialized as JSON)

        @return a hash with \c body (binary), \c content-type, \c status_code, and \c headers
    */
    private hash<auto> doRawPost(string path, auto body) {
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
        # Normalize path
        if (path[0] != "/") {
            path = "/" + path;
        }

        # Normalize header keys to lowercase for HTTP/2 compatibility
        hash<auto> hdr = map {$1.key.lwr(): $1.value}, rest.getDefaultHeaders().pairIterator();
        hdr."content-type" = MimeTypeJson;
        hdr."accept" = "*/*";

        binary json_body = binary(make_json(body));

        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST raw POST %y body size: %d", http_mask_url(path), json_body.size());
                }
                # the names that the client declared sensitive are given with the request, as the manager can be
                # shared with other clients
                hash<auto> raw = rest.getConnectionManager().request(rest.getUrl(), "POST", path,
                    hdr, json_body, NOTHING, True,
                    rest.limitRequestOptions(<HttpClientIo::HttpClientRequestOptions>{
                        "sensitive_headers": rest.getSensitiveHeaders(),
                    }));
                return processRawResponse(raw);
            } catch (hash<ExceptionInfo> ex) {
                if (retry(ex, \retries, "POST")) {
                    continue;
                }
                rethrow;
            }
        }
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
                if (retry(ex, \retries, method)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the ElevenLabs API error message if available
    /** ElevenLabs uses FastAPI/Pydantic error conventions with a polymorphic \c detail field in the body:
        - scalar string (e.g. \c "Not Found", \c "Method Not Allowed")
        - nested hash (e.g. \c {"status": "invalid_api_key", "message": "Invalid API key"}) on auth errors
        - list of per-field Pydantic entries (e.g. <tt>[{&quot;type&quot;:</tt> "...", "loc": ["body","field"], "msg": "...", "input": ...}])
          on 422 validation failures
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        *string detail = formatApiDetail(arg.body);
        if (detail.val()) {
            desc += ": " + detail;
        }
        return desc;
    }

    #! Renders the polymorphic \c detail field of an ElevenLabs error body into a human string
    /** @param body the parsed response body

        @return the formatted detail string, or \c NOTHING if the body cannot be meaningfully formatted
    */
    private *string formatApiDetail(auto body) {
        if (body.typeCode() != NT_HASH || !body.hasKey("detail")) {
            return NOTHING;
        }
        auto detail = body.detail;
        switch (detail.typeCode()) {
            case NT_STRING:
                return detail.val() ? detail : NOTHING;
            case NT_HASH: {
                if (!detail) {
                    return NOTHING;
                }
                *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(detail, ("message",));
                *string status = DataProvider::DataProviderErrorUtil::firstStringAt(detail, ("status",));
                if (msg.val() && status.val()) {
                    return sprintf("%s (status: %s)", msg, status);
                }
                return msg ?? status;
            }
            case NT_LIST: {
                if (!detail) {
                    return NOTHING;
                }
                list<string> parts = ();
                foreach auto e in (detail) {
                    if (e.typeCode() != NT_HASH) {
                        push parts, sprintf("%y", e);
                        continue;
                    }
                    *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(e, ("msg", "message"));
                    *string type_str = DataProvider::DataProviderErrorUtil::firstStringAt(e, ("type",));
                    string loc_str = "";
                    if (e.loc.typeCode() == NT_LIST && e.loc) {
                        list<string> segs = map $1.typeCode() == NT_STRING ? $1 : sprintf("%y", $1), e.loc;
                        loc_str = join(".", segs);
                    }
                    string part = loc_str;
                    if (msg.val()) {
                        part = part.val() ? part + ": " + msg : msg;
                    }
                    if (type_str.val()) {
                        part = part.val() ? part + sprintf(" (type: %s)", type_str) : type_str;
                    }
                    if (part.val()) {
                        push parts, part;
                    }
                }
                return parts ? "[" + join("; ", parts) + "]" : NOTHING;
            }
        }
        return NOTHING;
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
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
}
}
