# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestClientDataProvider class definition

/* RestClientDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RestClientDataProvider module
public namespace RestClientDataProvider {
#! The REST client data provider class, provides API classes as children
public class RestClientDataProviderBase inherits DataProvider::AbstractDataProvider {
    private {
        #! The REST client object
        RestClientIo::RestClientIo rest;
    }

    #! Creates the object
    constructor() {
    }

    #! Creates the object
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Accepts a LoggerInterface object for logging (or clears it)
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! This app opts out of the framework-injected generic API call child
    /** The @ref RestClientDataProvider::AppName "GenericRest" app registers
        @ref DataProvider::DataProviderAppInfo::disable_generic_api_call "disable_generic_api_call" because
        its canonical \c /call child already provides exactly this functionality; the runtime provider tree
        has to declare the same opt-out, as a provider cannot look up its own app.

        @return @ref False

        @since RestClientDataProvider 2.4
    */
    private bool hasGenericApiCallChildImpl() {
        return False;
    }

    #! Extracts per-call options from a request hash and collects any deprecated connection-level option names
    /** @param req the request hash
        @param deprecated_names optional reference populated with sorted names of any deprecated connection-level
        options present in @a req (option names only, never their values)

        @return a hash of per-call options to apply, or @ref nothing if none were set

        @since RestClientDataProvider 2.9.0
    */
    static *hash<auto> extractCallOptions(hash<auto> req, *reference<*list<string>> deprecated_names) {
        *hash<auto> opts;
        *list<string> dep;
        foreach string key in (keys req) {
            if (RestClientCallRequestDataType::PerCallOptions{key}) {
                if (exists req{key}) {
                    opts{key} = req{key};
                }
            } else if (RestClientCallRequestDataType::DeprecatedCallOptions{key}) {
                push dep, key;
            }
        }
        if (dep) {
            deprecated_names = sort(dep);
        }
        return opts;
    }

    #! Makes a REST request from a validated request hash, extracting per-call options and warning on deprecated ones
    private hash<auto> makeRequestWithDebugForReq(string meth, auto body, hash<auto> req) {
        *list<string> deprecated_options;
        *hash<auto> call_options = extractCallOptions(req, \deprecated_options);
        return makeRequestWithDebug(meth, body, getRequestPath(req), req.hdr, call_options, deprecated_options);
    }

    #! Makes a REST request with debug info collection
    /** @param meth the HTTP method (GET, POST, PUT, DELETE, etc.)
        @param body the request body (can be NOTHING for GET, DELETE, etc.)
        @param path the request path
        @param hdr optional request headers
        @param call_options optional per-call option overrides (see @ref RestClientCallRequestDataType::PerCallOptions)
        @param deprecated_options optional list of deprecated connection-level option names ignored for this call

        @return the response hash

        @since RestClientDataProvider 2.2
        @since RestClientDataProvider 2.9.0 added \a call_options and \a deprecated_options
    */
    private hash<auto> makeRequestWithDebug(string meth, auto body, string path, *hash<auto> hdr,
            *hash<auto> call_options, *list<string> deprecated_options) {
        if (deprecated_options) {
            warn("REST %s %s: ignoring deprecated connection-level call option(s) that have no effect on "
                "individual requests: %y", meth, rest.maskDiagnosticPath(path), deprecated_options);
        }
        *hash<string, bool> extra_sens = getEffectiveSensitiveHeaders(call_options);
        *hash<auto> safe_hdr = hdr ? RestClient::RestDiagnostics::headers(hdr, extra_sens) : NOTHING;
        debug("REST %s %s hdr=%y", meth, rest.maskDiagnosticPath(path), safe_hdr);

        date start_time = now_us();
        *string error_msg;
        hash<RestClient::RestResponseInfo> resp;

        try {
            resp = call_options
                ? rest.restDoRequestWithOptions(meth, path, body, hdr, call_options)
                : rest.restDoRequest(meth, path, body, hdr);
        } catch (hash<ExceptionInfo> ex) {
            error_msg = sprintf("%s: %s", ex.err, ex.desc);
            # Collect debug info even on error if collector is registered
            if (debugCollectionEnabled()) {
                # On REST-RESPONSE-ERROR the arg1 is a RestResponseInfo hash; reuse it
                *hash<RestClient::RestResponseInfo> err_resp;
                if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.typeCode() == NT_HASH) {
                    err_resp = cast<hash<RestClient::RestResponseInfo>>(ex.arg);
                }
                collectRestDebugInfo(meth, path, body, hdr, err_resp, start_time, error_msg, call_options);
            }
            rethrow;
        }

        # Collect debug info if collector is registered
        if (debugCollectionEnabled()) {
            collectRestDebugInfo(meth, path, body, hdr, resp, start_time, NOTHING, call_options);
        }

        return RestClientDataProviderBase::buildResponseHash(resp);
    }

    #! Returns the combined sensitive header set from the client and per-call options
    private *hash<string, bool> getEffectiveSensitiveHeaders(*hash<auto> call_options) {
        *hash<string, bool> extra_sens;
        if (*list<string> client_sens = rest.getSensitiveHeaders()) {
            extra_sens = RestClient::RestDiagnostics::normalizeHeaderNames(client_sens);
        }
        if (exists call_options.sensitive_headers) {
            *hash<string, bool> call_sens =
                RestClient::RestDiagnostics::normalizeHeaderNames(call_options.sensitive_headers);
            if (call_sens) {
                extra_sens = extra_sens ? extra_sens + call_sens : call_sens;
            }
        }
        return extra_sens;
    }

    #! Converts a @ref RestClient::RestResponseInfo hash to the REST data provider response shape
    static hash<auto> buildResponseHash(hash<RestClient::RestResponseInfo> resp) {
        return {
            "request-headers": resp.request_headers,
            "request-serialization": NOTHING,
            "request-uri": resp.request_path,
            "response-body": resp.body,
            "response-headers": resp.headers
                ? (map {$1.key.lwr(): $1.value}, resp.headers.pairIterator())
                : NOTHING,
            "response-headers-raw": resp.headers,
            "response-serialization": NOTHING,
            "response-uri": resp.request_path,
            "status-code": resp.status_code,
            "status-message": resp.headers.status_message,
        };
    }

    #! Collects REST request/response debug info
    private collectRestDebugInfo(string meth, string path, auto body, *hash<auto> req_hdr,
            *hash<RestClient::RestResponseInfo> resp, date start_time, *string error_msg,
            *hash<auto> call_options) {
        date end_time = now_us();
        int duration_ms = (end_time - start_time).durationMilliseconds();

        # Build full URL with password, path mask, and sensitive query parameters masked
        string url = rest.maskDiagnosticUrl(rest.getSafeUrl());
        if (path) {
            string safe_path = rest.maskDiagnosticPath(path);
            if (!url.endsWith("/") && !safe_path.startsWith("/")) {
                url += "/";
            }
            url += safe_path;
        }

        # Determine protocol from RestResponseInfo (h1/h2/h3 → HTTP/1.1/HTTP/2/HTTP/3)
        string protocol = "HTTP/1.1";
        switch (resp.protocol) {
            case "h2":
                protocol = "HTTP/2";
                break;
            case "h3":
                protocol = "HTTP/3";
                break;
        }

        *hash<auto> req_headers = resp.request_headers ?? req_hdr;
        *hash<string, bool> extra_sens = getEffectiveSensitiveHeaders(call_options);
        *data raw_req_body = body.typeCode() == NT_STRING || body.typeCode() == NT_BINARY
            ? body
            : (resp.request_body.typeCode() == NT_STRING || resp.request_body.typeCode() == NT_BINARY
                ? resp.request_body
                : NOTHING);
        *data raw_resp_body = resp.response_body_raw.typeCode() == NT_STRING
                || resp.response_body_raw.typeCode() == NT_BINARY
            ? resp.response_body_raw
            : (resp.body.typeCode() == NT_STRING || resp.body.typeCode() == NT_BINARY
                ? resp.body
                : NOTHING);

        # Merge original req_hdr over resp.request_headers so even on error responses (where
        # resp.request_headers is already redacted), RestDiagnostics::redact() still sees the
        # secret values to scrub any echoes in response headers, body, or error text
        *hash<auto> secret_source_hdr = (resp.request_headers ?? {}) + (req_hdr ?? {});
        hash<auto> redacted = RestClient::RestDiagnostics::redact({
            "url": url,
            "request_headers": req_headers,
            "response_headers": resp.headers,
            "request_body": raw_req_body,
            "response_body": raw_resp_body,
            "error": error_msg,
        }, secret_source_hdr, extra_sens);
        *hash<auto> safe_req_headers = redacted.request_headers;

        hash<DataProviderDebugInfo> debug_info = <DataProviderDebugInfo>{
            "operation": DPDI_OP_RESPONSE,
            "start_time": start_time,
            "end_time": end_time,
            "duration_ms": duration_ms,
            "url": redacted.url,
            "method": meth,
            "protocol": protocol,
            "status_code": resp.status_code,
            "status_message": resp.headers.status_message,
            "request_headers": safe_req_headers,
            "response_headers": redacted.response_headers,
            "request_body": redacted.request_body,
            "response_body": redacted.response_body,
            "request_content_type": safe_req_headers."Content-Type" ?? safe_req_headers."content-type",
            "response_content_type": resp.content_type,
            "request_size": body.typeCode() == NT_BINARY ? body.size() :
                (body.typeCode() == NT_STRING ? body.length() : NOTHING),
            "response_size": resp.body.typeCode() == NT_BINARY ? resp.body.size() :
                (resp.body.typeCode() == NT_STRING ? resp.body.length() : NOTHING),
            "http2": protocol == "HTTP/2",
            "tls": url =~ /^https:/i,
            "error": redacted.error,
        };

        collectDebugInfo(debug_info);
    }

    #! Returns the request path for the given request
    static string getRequestPath(hash<auto> req) {
        if (req.query_args) {
            list<string> parts = ();
            foreach hash<auto> i in (req.query_args.pairIterator()) {
                if (i.value.typeCode() == NT_LIST && !i.value) {
                    continue;
                }
                push parts, sprintf("%s=%s", i.key, RestClientDataProviderBase::getUriValue(i.value));
            }
            if (parts) {
                if (req.path =~ /\?/) {
                    req.path += "&";
                } else {
                    req.path += "?";
                }
                req.path += foldl $1 + "&" + $2, parts;
            }
        }
        return req.path;
    }

    #! Returns the value for the given query argument
    static string getUriValue(auto v) {
        switch (v.typeCode()) {
            case NT_BOOLEAN:
                return v ? "true" : "false";
            case NT_LIST:
                return (foldl $1 + "," + $2, (map RestClientDataProviderBase::getUriValue($1), v)) ?? "";
            case NT_STRING:
                return v;
            default:
                return v.toString();
        }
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