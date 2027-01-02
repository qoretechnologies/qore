# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore CloseDataProvider module definition

/*  CloseDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the CloseDataProvider module
public namespace CloseDataProvider {

#! Base class for Close data providers
public class CloseDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Base constructor options for Close data providers
        const BaseConstructorOptions = {
            "closerestclient": <DataProviderOptionInfo>{
                "display_name": "Close REST client",
                "short_desc": "The CloseRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("CloseRestClient::CloseRestClientIo")),
                "desc": "The `CloseRestClientIo` object to use for API calls",
            },
            "closerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Close REST client options",
                "short_desc": "Options for creating a CloseRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `CloseRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        CloseRestClient::CloseRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *CloseRestClient::CloseRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *CloseRestClient::CloseRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(CloseRestClient::CloseRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(CloseRestClient::CloseRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.closerestclient) {
            rest = copts.closerestclient;
        } else {
            hash<auto> client_opts = copts.closerestclient_options ?? {};
            rest = new CloseRestClient::CloseRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    CloseRestClient::CloseRestClientIo getRestClient() {
        AutoLock al(rest_lock);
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
    *CloseRestClient::CloseRestConnection getConnection() {
        AutoLock al(rest_lock);
        return conn;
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
        bool locked = False;
        on_exit if (locked) {
            rest_lock.unlock();
        }
        rest_lock.lock();
        locked = True;
        *CloseRestClient::CloseRestClientIo cur_rest = rest;
        *CloseRestClient::CloseRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Close API
    /** @param path the API path (relative to /api/v1)
        @param params optional query parameters
        @return the response body or an empty hash if absent. REST client exceptions propagate to the caller.
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Close API
    /** @param path the API path (relative to /api/v1)
        @param body the request body
        @return the response body or an empty hash if absent. REST client exceptions propagate to the caller.
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Close API
    /** @param path the API path (relative to /api/v1)
        @param body the request body
        @return the response body or an empty hash if absent. REST client exceptions propagate to the caller.
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Close API
    /** @param path the API path (relative to /api/v1)
        @return the response body or an empty hash if absent. REST client exceptions propagate to the caller.
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Reads records from a GET endpoint using offset-based pagination
    /** Close uses _limit/_skip with has_more for standard CRUD endpoints.

        @param path the API path
        @param params optional query parameters
        @param limit optional maximum number of records to return without a condition. Zero skips the request.
        @param where_cond optional condition used to count matches while reading pages
        @param search_options search options that determine how many matches to read when a condition is present
        @return the records read, including nonmatching records on the pages read for client-side filtering

        @throw PAGINATION-ERROR the server reports more records but returns an empty page
    */
    list<hash<auto>> fetchAllPages(string path, *hash<auto> params, *int limit,
            *hash<auto> where_cond, *hash<auto> search_options) {
        if (exists limit && limit == 0) {
            return ();
        }
        *int target = where_cond ? AbstractDataProvider::getTargetRecordCount(search_options) : limit;
        if (exists target && target == 0) {
            return ();
        }
        list<hash<auto>> results = ();
        int matched = 0;
        int skip = 0;
        int page_size = DefaultPageSize;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            # "auto!": a caller's literal params may be narrowed, e.g. to hash<string, string> for {"q": "x"},
            # and adding the int "_limit" key would then raise RUNTIME-TYPE-ERROR
            hash<auto!> qparams = params ?? {};
            qparams._limit = page_size;
            qparams._skip = skip;
            hash<auto> response = doGet(path, qparams);
            if (response.data) {
                results += response.data;
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(response.data, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }
            if (!response.has_more) {
                break;
            }
            if (!response.data || !response.data.size()) {
                throw "PAGINATION-ERROR", sprintf("Close API returned has_more=True for %s with an empty data page; "
                    "cannot determine next _skip offset", path);
            }
            skip += response.data.size();
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(skip), ++page_num);
        }
        return results;
    }

    #! Fetches event log pages using cursor-based pagination
    /** Close's Event Log uses _cursor/cursor_next for pagination.

        @param params query parameters (must include object_type and action)
        @param limit optional maximum number of records to return without a condition. Zero skips the request.
        @param where_cond optional condition used to count matches while reading pages
        @param search_options search options that determine how many matches to read when a condition is present
        @return events in API order, including nonmatching events on the pages read for client-side filtering

        @throw PAGINATION-CYCLE-ERROR the server repeats a cursor
    */
    list<hash<auto>> fetchEventPages(hash<auto> params, *int limit,
            *hash<auto> where_cond, *hash<auto> search_options) {
        if (exists limit && limit == 0) {
            return ();
        }
        *int target = where_cond ? AbstractDataProvider::getTargetRecordCount(search_options) : limit;
        if (exists target && target == 0) {
            return ();
        }
        list<hash<auto>> results = ();
        int matched = 0;
        *string cursor;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            hash<auto> qparams = params;
            if (cursor) {
                qparams._cursor = cursor;
            }
            hash<auto> response = doGet("event", qparams);
            if (response.data) {
                results += response.data;
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(response.data, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }
            cursor = response.cursor_next;
            if (!cursor) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page_num);
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body hash

        @throw CLOSE-ERROR the HTTP method is unsupported
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "CLOSE-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(ex, \retries, method)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    /** @param ex the exception info
        @param retries reference to retry counter
        @param method the HTTP method used to decide whether the request can be repeated
        @return True if the request should be retried
    */
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        # Retry on certain socket errors
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            ++retries;
            # Exponential backoff
            DataProviderRetryUtil::waitTransportRetry(pow(2, retries));
            return True;
        }
        # Retry on rate limit errors (HTTP 429)
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            ++retries;
            *string rate_reset = ex.arg.headers."rate-reset";
            int wait_secs = rate_reset.val() ? rate_reset.toInt() : 5;
            if (wait_secs < 1 || wait_secs > 60) {
                wait_secs = 5;
            }
            sleep(wait_secs * 1000ms);
            return True;
        }
        return False;
    }

    #! Builds a query string from a hash of parameters
    /** @param params the hash of query parameters
        @return the URL-encoded query string
    */
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "leads": True,
            "contacts": True,
            "opportunities": True,
            "users": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "leads": return getReferenceLeads();
            case "contacts": return getReferenceContacts();
            case "opportunities": return getReferenceOpportunities();
            case "users": return getReferenceUsers();
        }
    }

    #! Returns available leads for reference data
    private *list<hash<AllowedValueInfo>> getReferenceLeads() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("lead", {"_limit": DefaultPageSize});
            if (response.data) {
                foreach hash<auto> lead in (response.data) {
                    string display_name = lead.display_name ?? sprintf("Lead %s", lead.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": lead.status_label ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, lead.id),
                        "value": string(lead.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available contacts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceContacts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("contact", {"_limit": DefaultPageSize});
            if (response.data) {
                foreach hash<auto> contact in (response.data) {
                    string display_name = contact.name ?? sprintf("Contact %s", contact.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": contact.title ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, contact.id),
                        "value": string(contact.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available opportunities for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOpportunities() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("opportunity", {"_limit": DefaultPageSize});
            if (response.data) {
                foreach hash<auto> opp in (response.data) {
                    string display_name = opp.lead_name
                        ?? sprintf("Opportunity %s", opp.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": opp.status_label ?? "",
                        "desc": sprintf("%s - %s (ID: %s)", display_name,
                            opp.status_label ?? "", opp.id),
                        "value": string(opp.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("user");
            if (response.data) {
                foreach hash<auto> user in (response.data) {
                    string display_name = trim(sprintf("%s %s",
                        user.first_name ?? "", user.last_name ?? ""));
                    if (!display_name.val()) {
                        display_name = user.email ?? sprintf("User %s", user.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": user.email ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, user.id),
                        "value": string(user.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Formats a date for Close API parameters (ISO 8601)
    static string formatDateTime(date dt) {
        return dt.format("YYYY-MM-DDTHH:mm:SS.msZ");
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private CloseRestClient::CloseRestClientIo getActiveRestClient() {
        return active_poll_rest ?? getRestClient();
    }

    #! Runs a polling cycle with a single snapshot of @ref rest and releases it on exit
    private auto runWithRestSnapshot(code call) {
        active_poll_rest = getRestClient();
        on_exit remove active_poll_rest;
        return call();
    }

    #! Replaces @ref rest in place under @ref rest_lock
    private updateConnectionObjectsImpl(object conn, object connobj) {
        if (!(connobj instanceof CloseRestClient::CloseRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"CloseRestClient::CloseRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        CloseRestClient::CloseRestClientIo r = cast<CloseRestClient::CloseRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof CloseRestClient::CloseRestConnection) {
                self.conn = cast<CloseRestClient::CloseRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *CloseRestClient::CloseRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace CloseDataProvider
