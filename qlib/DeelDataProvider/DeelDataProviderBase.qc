# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DeelDataProviderBase.qc base class for Deel data providers

/*  DeelDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DeelDataProvider module
public namespace DeelDataProvider {

#! Base class for Deel data providers
public class DeelDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PATCH": True,
            "DELETE": False,
        };

        #! Base constructor options for Deel data providers
        const BaseConstructorOptions = {
            "deelrestclient": <DataProviderOptionInfo>{
                "display_name": "Deel REST client",
                "short_desc": "The DeelRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("DeelRestClient::DeelRestClientIo")),
                "desc": "The `DeelRestClientIo` object to use for API calls",
            },
            "deelrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Deel REST client options",
                "short_desc": "Options for creating a DeelRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `DeelRestClientIo` object if one is not provided "
                    "directly: `apikey`, `url`, `proxy`, `timeout`, `connect_timeout`, `http_version`, "
                    "`max_redirects`, `headers` and the TLS client options of `HttpClientIo::HttpClientTlsOptions` "
                    "(the CA certificates, a trust store, a pinned certificate and a client certificate); an option "
                    "that turns the verification of the server's TLS certificate off (`ssl_verify_cert` false, "
                    "`accept_all_certs` true, an `ssl_verify_mode` without `SSL_VERIFY_PEER`) is refused",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        DeelRestClient::DeelRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *DeelRestClient::DeelRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *DeelRestClient::DeelRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(DeelRestClient::DeelRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(DeelRestClient::DeelRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.deelrestclient) {
            rest = copts.deelrestclient;
        } else {
            # Only pass known-safe options to the REST client to prevent callers from injecting unexpected
            # configuration; the TLS client options are passed on, but an option that turns the verification of the
            # server off is refused (qore#9124)
            hash<auto> all_client_opts = copts.deelrestclient_options ?? {};
            hash<auto> client_opts = all_client_opts{
                "apikey", "url", "proxy", "timeout", "connect_timeout",
                "http_version", "max_redirects", "headers",
            } + HttpClientIo::http_client_tls_client_options(all_client_opts, False, "CONSTRUCTOR-ERROR");
            rest = new DeelRestClient::DeelRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    DeelRestClient::DeelRestClientIo getRestClient() {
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
    *DeelRestClient::DeelRestConnection getConnection() {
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
        *DeelRestClient::DeelRestClientIo cur_rest = rest;
        *DeelRestClient::DeelRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Deel API
    /** @param path the API path (relative to /rest/v2)
        @param params optional query parameters
        @return the response body

        @throw DEEL-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Deel API
    /** @param path the API path (relative to /rest/v2)
        @param body the request body
        @return the response body

        @throw DEEL-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PATCH request to the Deel API
    /** @param path the API path (relative to /rest/v2)
        @param body the request body
        @return the response body

        @throw DEEL-API-ERROR if the response indicates an error
    */
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Deel API
    /** @param path the API path (relative to /rest/v2)
        @return the response body

        @throw DEEL-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Reads records from a GET endpoint using offset-based pagination
    /** @param path the API path
        @param result_key the list field in the \c data object, or in the response itself when
               \c data is neither a list nor an object. A list in \c data is read directly.
        @param params optional query parameters
        @param limit optional maximum number of records to return without a condition. Zero skips the request.
        @param where_cond optional condition used to count matches while reading pages
        @param search_options search options that determine how many matches to read when a condition is present
        @return the records read, including nonmatching records on the pages read for client-side filtering

        @throw PAGINATION-ERROR the server returns an empty page before the reported total
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params, *int limit,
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
        int offset = 0;
        int page_size = DefaultPageSize;
        if (limit && limit < page_size) {
            page_size = limit;
        }
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            hash<auto> qparams = (params ?? {}) + {
                "limit": page_size,
                "offset": offset,
            };
            hash<auto> response = doGet(path, qparams);

            # Deel API returns data as a list directly in response.data,
            # or occasionally as a hash with a named key (legacy endpoints)
            list<auto> page_data;
            if (response.data.typeCode() == NT_LIST) {
                page_data = response.data;
            } else if (response.data.typeCode() == NT_HASH) {
                page_data = response.data{result_key} ?? ();
            } else {
                page_data = response{result_key} ?? ();
            }

            if (page_data) {
                results += page_data;
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(page_data, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }
            # Check if there are more pages: total can be in page.total_rows,
            # data.meta.total, or meta.total; otherwise stop when page is smaller
            # than the requested page_size (a partial page means last page)
            int total = response.page.total_rows ?? response.data.meta.total
                ?? response.meta.total ?? 0;
            if (total > 0) {
                if (results.size() >= total) {
                    break;
                }
                if (!page_data.size()) {
                    throw "PAGINATION-ERROR", sprintf("Deel API returned an empty page for %s while total=%d > "
                        "collected=%d; cannot determine next offset", path, total, results.size());
                }
                offset += page_data.size();
                if (offset >= total) {
                    break;
                }
            } else {
                if (!page_data || page_data.size() < page_size) {
                    break;
                }
                offset += page_data.size();
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(offset), ++page_num);
        }
        return results;
    }

    #! Formats a date/time for Deel API parameters (ISO 8601)
    static string formatDateTime(date dt) {
        return dt.format("YYYY-MM-DDTHH:mm:SSZ");
    }

    #! Formats a date for Deel API date-only parameters (YYYY-MM-DD)
    static string formatDate(date dt) {
        return dt.format("YYYY-MM-DD");
    }

    #! Makes a REST request with retry handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body hash

        Deel API error responses contain an "errors" array or "error" object.

        @throw DEEL-ERROR the HTTP method is unsupported
        @throw DEEL-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "DEEL-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                checkResponse(response);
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
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries, string method) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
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
            if (exists val) {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data types
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "contracts": True,
            "workers": True,
            "timesheets": True,
            "adjustments": True,
            "time_off_types": True,
            "time_off_requests": True,
            "invoices": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "contracts": return getReferenceContracts();
            case "workers": return getReferenceWorkers();
            case "timesheets": return getReferenceTimesheets();
            case "adjustments": return getReferenceAdjustments();
            case "time_off_types": return getReferenceTimeOffTypes();
            case "time_off_requests": return getReferenceTimeOffRequests();
            case "invoices": return getReferenceInvoices();
        }
    }

    #! Returns available contracts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceContracts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> records = fetchAllPages("contracts", "contracts", NOTHING, DefaultPageSize);
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = record.title ?? id;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.status ?? "unknown",
                    "desc": sprintf("%s (Status: %s)", display_name, record.status ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceContracts: error fetching contracts: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available workers for reference data
    private *list<hash<AllowedValueInfo>> getReferenceWorkers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> records = fetchAllPages("people", "people", NOTHING, DefaultPageSize);
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = (record.first_name ?? "") + " " + (record.last_name ?? "");
                display_name = trim(display_name);
                if (!display_name.val()) {
                    display_name = record.email ?? id;
                }
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.email ?? id,
                    "desc": sprintf("%s (%s)", display_name, record.email ?? id),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceWorkers: error fetching workers: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available timesheets for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTimesheets() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> records = fetchAllPages("timesheets", "timesheets", NOTHING, DefaultPageSize);
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = sprintf("Timesheet %s - %s", id, record.date ?? "unknown");
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.status ?? "unknown",
                    "desc": sprintf("%s (Status: %s)", display_name, record.status ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceTimesheets: error fetching timesheets: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available invoice adjustments for reference data
    private *list<hash<AllowedValueInfo>> getReferenceAdjustments() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> records = fetchAllPages("invoice-adjustments", "adjustments", NOTHING, DefaultPageSize);
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = sprintf("Adjustment %s - %s", id, record.reason ?? "no reason");
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.status ?? "unknown",
                    "desc": sprintf("%s (Status: %s)", display_name, record.status ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceAdjustments: error fetching adjustments: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available time-off types/entitlements for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTimeOffTypes() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # time_offs uses pageSize and cursor-based pagination
            hash<auto> response = doGet("time_offs", {"pageSize": DefaultPageSize});
            list<auto> records = response{"data"} ?? ();
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = record.name ?? id;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.type ?? "unknown",
                    "desc": sprintf("%s (%s)", display_name, record.type ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceTimeOffTypes: error fetching time-off types: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available time-off requests for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTimeOffRequests() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # time_offs uses pageSize and cursor-based pagination
            hash<auto> response = doGet("time_offs", {"pageSize": DefaultPageSize});
            list<auto> records = response{"data"} ?? ();
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = sprintf("Time-Off Request %s (%s to %s)",
                    id, record.start_date ?? "?", record.end_date ?? "?");
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.status ?? "unknown",
                    "desc": sprintf("%s (Status: %s)", display_name, record.status ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceTimeOffRequests: error fetching requests: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Returns available invoices for reference data
    private *list<hash<AllowedValueInfo>> getReferenceInvoices() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> records = fetchAllPages("invoices", "invoices", NOTHING, DefaultPageSize);
            foreach hash<auto> record in (records) {
                string id = string(record.id);
                string display_name = sprintf("Invoice %s", id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": record.status ?? "unknown",
                    "desc": sprintf("%s (Status: %s)", display_name, record.status ?? "unknown"),
                    "value": id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceInvoices: error fetching invoices: %s",
                log_get_masked_exception_desc(ex));
        }
        return rv;
    }

    #! Checks the Deel API response for errors
    /** @param response the API response hash

        Deel returns errors in various formats depending on the endpoint.

        @throw DEEL-API-ERROR if the response contains errors
    */
    private checkResponse(hash<auto> response) {
        # Check for errors array
        if (response.body.errors) {
            list<auto> errors = response.body.errors;
            if (errors.size() > 0) {
                string err_msg;
                foreach auto error in (errors) {
                    if (err_msg.val()) {
                        err_msg += "; ";
                    }
                    if (error.typeCode() == NT_HASH) {
                        err_msg += error.message ?? error.detail ?? error.code ?? "Unknown error";
                    } else {
                        err_msg += string(error);
                    }
                }
                throw "DEEL-API-ERROR", err_msg, response.body;
            }
        }
        # Check for single error object
        if (response.body.error) {
            auto err = response.body.error;
            string err_msg;
            if (err.typeCode() == NT_HASH) {
                err_msg = err.message ?? err.detail ?? "API error";
            } else {
                err_msg = string(err);
            }
            throw "DEEL-API-ERROR", err_msg, response.body;
        }
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private DeelRestClient::DeelRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof DeelRestClient::DeelRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"DeelRestClient::DeelRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        DeelRestClient::DeelRestClientIo r = cast<DeelRestClient::DeelRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof DeelRestClient::DeelRestConnection) {
                self.conn = cast<DeelRestClient::DeelRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *DeelRestClient::DeelRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace DeelDataProvider
