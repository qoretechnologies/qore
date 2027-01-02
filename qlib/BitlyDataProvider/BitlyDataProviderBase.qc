# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore BitlyDataProvider module definition

/*  BitlyDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BitlyDataProvider module
public namespace BitlyDataProvider {

#! Base class for Bitly data providers
public class BitlyDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Bitly data providers
        const BaseConstructorOptions = {
            "bitlyrestclient": <DataProviderOptionInfo>{
                "display_name": "Bitly REST client",
                "short_desc": "The BitlyRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo")),
                "desc": "The RestClientIo object to use for API calls",
            },
            "bitlyrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Bitly REST client options",
                "short_desc": "Options for creating a BitlyRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a BitlyRestClientIo object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls (async RestClientIo)
        RestClientIo::RestClientIo rest;

        #! The connection object, if applicable
        *BitlyRestClient::BitlyRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(BitlyRestClient::BitlyRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync(True);
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.bitlyrestclient) {
            rest = copts.bitlyrestclient;
        } else {
            hash<auto> client_opts = copts.bitlyrestclient_options ?? {};
            rest = new BitlyRestClient::BitlyRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership)
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the connection, if any
    *BitlyRestClient::BitlyRestConnection getConnection() {
        return conn;
    }

    #! Makes a GET request to the Bitly API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Bitly API
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PATCH request to the Bitly API
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Bitly API
    /** @param path the API path
        @return an empty hash on success (204 No Content)
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches pages from a GET endpoint using cursor-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return when \a where_cond is not given (also caps the page
        size; \c 0 returns an empty list immediately)
        @param where_cond optional local filter condition; when given, pages are fetched until at least the target
        match count from \a search_options is met and whole fetched pages (including non-matching records) are returned
        for caller-side filtering
        @param search_options optional search options (such as \c limit and \c offset) used with \a where_cond to
        compute the target matching-record count
        @return a list of fetched records: sliced to at most \a limit when \a where_cond is not given, or whole
        fetched pages (including non-matching records) through the page reaching the target match count when
        \a where_cond is given
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params,
            *int limit, *hash<auto> where_cond, *hash<auto> search_options) {
        if (exists limit && limit == 0) {
            return ();
        }
        *int target = where_cond ? AbstractDataProvider::getTargetRecordCount(search_options) : limit;
        if (exists target && target == 0) {
            return ();
        }
        list<hash<auto>> results = ();
        int matched = 0;
        int page_size = limit && limit < DefaultPageSize ? limit : DefaultPageSize;
        *string cursor;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            # "auto!": a caller's literal params may be narrowed, e.g. to hash<string, string> for {"q": "x"},
            # and adding the int "size" key would then raise RUNTIME-TYPE-ERROR
            hash<auto!> qparams = params ?? {};
            qparams.size = page_size;
            if (cursor) {
                qparams.search_after = cursor;
            }

            hash<auto> response = doGet(path, qparams);
            if (response{result_key}) {
                results += response{result_key};
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(response{result_key}, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }
            # Check for next page cursor
            cursor = response.pagination.search_after;
            if (!cursor) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page_num);
        }
        return results;
    }

    #! Encodes a bitlink for use in URL paths
    /** Bitlinks contain "/" (e.g., "bit.ly/abc123") which must be encoded as %2F in path
        parameters
    */
    static string encodeBitlink(string bitlink) {
        return replace(bitlink, "/", "%2F");
    }

    #! Makes a REST request with retry and rate limit handling
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                hash<auto> response;
                switch (method) {
                    case "GET":
                        response = rest.restGet(path);
                        break;
                    case "POST":
                        response = rest.restPost(path, body);
                        break;
                    case "PATCH":
                        response = rest.restPatch(path, body);
                        break;
                    case "DELETE":
                        response = rest.restDel(path);
                        break;
                    default:
                        throw "BITLY-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(ex, \retries, method)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the Bitly API error message if available
    /** Bitly errors follow the OpenAPI-defined \c Error schema:
        \c {"message": "<CODE>", "description": "<prose>", "resource": "...", "errors": [{"field": "...",
        "error_code": "...", "message": "..."}]}. \c message carries an all-caps code (e.g. \c UNAUTHORIZED,
        \c INVALID_ARG_LONG_URL), while \c description carries human-readable prose; either or both may be
        present. \c errors[] is populated for field-level validation failures.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body, ("message",));
        *string prose = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body, ("description",));
        *string resource = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body, ("resource",));
        string primary;
        if (msg.val() && prose.val()) {
            primary = sprintf("%s: %s", msg, prose);
        } else if (prose.val()) {
            primary = prose;
        } else if (msg.val()) {
            primary = msg;
        }
        if (primary.val()) {
            desc = resource.val()
                ? sprintf("%s: %s (resource: %s)", desc, primary, resource)
                : sprintf("%s: %s", desc, primary);
        }
        if (arg.body.typeCode() == NT_HASH) {
            *string field_errs = DataProvider::DataProviderErrorUtil::formatFieldErrors(arg.body.errors);
            if (field_errs.val()) {
                desc += " " + field_errs;
            }
        }
        return desc;
    }

    #! Checks if a request should be retried
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        # Retry on certain socket errors
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            ++retries;
            DataProviderRetryUtil::waitTransportRetry(pow(2, retries));
            return True;
        }
        # Retry on rate limit errors (HTTP 429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            ++retries;
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : 5;
            if (wait_secs < 1 || wait_secs > 60) {
                wait_secs = 5;
            }
            sleep(wait_secs * 1000ms);
            return True;
        }
        return False;
    }

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (!exists val) {
                continue;
            }
            if (val.typeCode() == NT_LIST) {
                foreach auto item in (val) {
                    if (exists item) {
                        parts += sprintf("%s=%s", key, encodeQueryValue(string(item)));
                    }
                }
            } else {
                parts += sprintf("%s=%s", key, encodeQueryValue(string(val)));
            }
        }
        return parts.join("&");
    }

    #! Encodes a single query parameter value
    private static string encodeQueryValue(string sval) {
        sval = replace(sval, "%", "%25");
        sval = replace(sval, "&", "%26");
        sval = replace(sval, "=", "%3D");
        sval = replace(sval, "#", "%23");
        sval = replace(sval, "+", "%2B");
        sval = replace(sval, " ", "%20");
        return sval;
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "bitlinks": True,
            "groups": True,
            "organizations": True,
            "campaigns": True,
            "qrcodes": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type,
            *hash<auto> action_opts) {
        switch (type) {
            case "bitlinks": return getReferenceBitlinks(action_opts);
            case "groups": return getReferenceGroups();
            case "organizations": return getReferenceOrganizations();
            case "campaigns": return getReferenceCampaigns(action_opts);
            case "qrcodes": return getReferenceQrCodes(action_opts);
        }
    }

    #! Returns available bitlinks for reference data
    private *list<hash<AllowedValueInfo>> getReferenceBitlinks(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # Need a group_guid to list bitlinks; try to get the default group
            *string group_guid = action_opts.group_guid;
            if (!group_guid) {
                hash<auto> groups = doGet("groups");
                if (groups.groups) {
                    group_guid = groups.groups[0].guid;
                }
            }
            if (!group_guid) {
                return rv;
            }
            list<hash<auto>> links = fetchAllPages("groups/" + group_guid + "/bitlinks",
                "links", NOTHING, 100);
            foreach hash<auto> link in (links) {
                string display = link.title.val()
                    ? sprintf("%s (%s)", link.title, link.id)
                    : link.id;
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": link.long_url,
                    "desc": sprintf("%s → %s", link.id, link.long_url),
                    "value": link.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch bitlinks reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available groups for reference data
    private *list<hash<AllowedValueInfo>> getReferenceGroups() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("groups");
            if (response.groups) {
                foreach hash<auto> group in (response.groups) {
                    rv += <AllowedValueInfo>{
                        "display_name": group.name,
                        "short_desc": group.guid,
                        "desc": sprintf("%s (GUID: %s)", group.name, group.guid),
                        "value": group.guid,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch groups reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available organizations for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOrganizations() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("organizations");
            if (response.organizations) {
                foreach hash<auto> org in (response.organizations) {
                    rv += <AllowedValueInfo>{
                        "display_name": org.name,
                        "short_desc": org.guid,
                        "desc": sprintf("%s (GUID: %s, Tier: %s)", org.name, org.guid,
                            org.tier_display_name ?? org.tier ?? "N/A"),
                        "value": org.guid,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch organizations reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available campaigns for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCampaigns(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            *string group_guid = action_opts.group_guid;
            hash<auto> params;
            if (group_guid) {
                params.group_guid = group_guid;
            }
            hash<auto> response = doGet("campaigns", params);
            if (response.campaigns) {
                foreach hash<auto> campaign in (response.campaigns) {
                    rv += <AllowedValueInfo>{
                        "display_name": campaign.name,
                        "short_desc": campaign.guid,
                        "desc": sprintf("%s (GUID: %s)", campaign.name, campaign.guid),
                        "value": campaign.guid,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch campaigns reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available QR codes for reference data
    private *list<hash<AllowedValueInfo>> getReferenceQrCodes(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # QR codes are listed per group
            *string group_guid = action_opts.group_guid;
            if (!group_guid) {
                hash<auto> groups = doGet("groups");
                if (groups.groups) {
                    group_guid = groups.groups[0].guid;
                }
            }
            if (!group_guid) {
                return rv;
            }
            list<hash<auto>> qrcodes = fetchAllPages(
                "groups/" + group_guid + "/qr-codes", "qr_codes", NOTHING, 100);
            foreach hash<auto> qr in (qrcodes) {
                string display = qr.title.val()
                    ? sprintf("%s (%s)", qr.title, qr.qrcode_id)
                    : string(qr.qrcode_id);
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": string(qr.qrcode_id),
                    "value": string(qr.qrcode_id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch QR codes reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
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

} # namespace BitlyDataProvider
