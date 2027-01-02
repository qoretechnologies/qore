# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file TableauDataProviderBase.qc base class for Tableau data providers

/*  TableauDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the TableauDataProvider module
public namespace TableauDataProvider {

#! Base class for Tableau data providers
public class TableauDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Base constructor options for Tableau data providers
        const BaseConstructorOptions = {
            "tableaurestclient": <DataProviderOptionInfo>{
                "display_name": "Tableau REST client",
                "short_desc": "The TableauRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("TableauRestClient::TableauRestClientIo")),
                "desc": "The `TableauRestClientIo` object to use for API calls",
            },
            "tableaurestclient_options": <DataProviderOptionInfo>{
                "display_name": "Tableau REST client options",
                "short_desc": "Options for creating a TableauRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `TableauRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        TableauRestClient::TableauRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *TableauRestClient::TableauRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *TableauRestClient::TableauRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(TableauRestClient::TableauRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(TableauRestClient::TableauRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.tableaurestclient) {
            rest = copts.tableaurestclient;
        } else {
            hash<auto> client_opts = copts.tableaurestclient_options ?? {};
            rest = new TableauRestClient::TableauRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    TableauRestClient::TableauRestClientIo getRestClient() {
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
    *TableauRestClient::TableauRestConnection getConnection() {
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
        *TableauRestClient::TableauRestClientIo cur_rest = rest;
        *TableauRestClient::TableauRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Tableau API
    /** @param path the API path (relative, will be prefixed with sites/{site-luid}/ by REST client)
        @param params optional query parameters
        @return the response body

        @throw TABLEAU-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Tableau API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw TABLEAU-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Tableau API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw TABLEAU-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Tableau API
    /** @param path the API path
        @return the response body

        @throw TABLEAU-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches pages from a GET endpoint using page-number pagination
    /** @param path the API path
        @param result_key the dot-separated key path in the response containing the result list
        (e.g., "datasources.datasource" or "projects.project")
        @param params optional query parameters
        @param limit optional maximum number of results to return when \a where_cond is not given (\c 0 returns an
        empty list immediately)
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
        int page = 1;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> qparams = params ?? {};
            qparams.pageSize = DefaultPageSize;
            qparams.pageNumber = page;
            hash<auto> response = doGet(path, qparams);

            # Navigate the nested result key path (e.g., "datasources.datasource")
            auto items = getNestedValue(response, result_key);
            list<auto> page_items = ();
            if (items) {
                if (items.typeCode() == NT_HASH) {
                    # Single result wrapped in a hash instead of a list
                    page_items = (items,);
                } else if (items.typeCode() == NT_LIST) {
                    page_items = items;
                }
            }
            if (page_items) {
                results += page_items;
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(page_items, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }

            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }

            # Check pagination info
            *hash<auto> pagination = response.pagination;
            if (!pagination) {
                break;
            }
            int total = int(pagination.totalAvailable);
            if (results.size() >= total) {
                break;
            }
            int eff_page_size = int(pagination.pageSize ?? 0);
            if (eff_page_size > 0 && page * eff_page_size >= total) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }
        return results;
    }

    #! Gets a nested value from a hash using a dot-separated key path
    /** @param h the hash to navigate
        @param key_path dot-separated key path (e.g., "datasources.datasource")
        @return the value at the specified path
    */
    static auto getNestedValue(hash<auto> h, string key_path) {
        list<string> parts = key_path.split(".");
        auto val = h;
        foreach string part in (parts) {
            if (val.typeCode() != NT_HASH) {
                return NOTHING;
            }
            val = val{part};
        }
        return val;
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param download return the entire response with a bounded binary body for a datasource download
        @return the response body hash, or the full response for a download

        @throw TABLEAU-ERROR if the HTTP method is unsupported
        @throw TABLEAU-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING, bool download = False) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "TABLEAU-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                TableauRestClient::TableauRestClientIo client = getActiveRestClient();
                if (download) {
                    int limit = client.getConnectionManager().getMaxResponseBodySize();
                    if (!limit || limit > 64 * 1024 * 1024) {
                        limit = 64 * 1024 * 1024;
                    }
                    hash<auto> file = client.restDoRequestWithOptions(method, path, NOTHING, NOTHING,
                        {"raw_response": True, "max_response_body_size": limit});
                    checkResponse(file);
                    return file;
                }
                hash<auto> response = client.restDoRequest(method, path, send_body ? body : NOTHING);

                checkResponse(response);
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    /** A transport error in @ref TableauDataProvider::RetrySet "RetrySet" is retried up to
        @ref TableauDataProvider::MaxRetries "MaxRetries" times after 2, 4 and 8 units of the
        @ref DataProvider::DataProviderRetryUtil::getTransportRetryDelayUnit() "transport retry delay" (seconds by
        default), unless the name of the server cannot be resolved; a rate-limited request is retried after the time
        given by the server's \c Retry-After header if it is from 1 to 60 seconds, and after 5 seconds otherwise
        (see @ref waitForRateLimit()).  Nothing is retried while
        @ref DataProvider::DataProviderRetryUtil::retriesSuppressed() "retries are suppressed".
    */
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || (ex.err != "TABLEAU-SESSION-TIMEOUT"
                    && !RestClientIo::RestClientIo::canRepeatRequest(method, ex))) {
            return False;
        }
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            ++retries;
            DataProviderRetryUtil::waitTransportRetry(pow(2, retries));
            return True;
        }
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            ++retries;
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : 5;
            if (wait_secs < 1 || wait_secs > 60) {
                wait_secs = 5;
            }
            waitForRateLimit(seconds(wait_secs));
            return True;
        }
        return False;
    }

    #! Waits before a rate-limited request is made again
    /** Called by @ref retryRequest() after a rate-limited response (HTTP 429) before the request is made again; not
        called while @ref DataProvider::DataProviderRetryUtil::retriesSuppressed() "retries are suppressed".  A
        subclass can override it, for example a test that records the waits instead of waiting.

        @param delay the time to wait
    */
    private waitForRateLimit(date delay) {
        usleep(delay);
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

    #! Checks the Tableau API response for errors
    /** Tableau returns errors as:
        @code
        {"error": {"summary": "...", "detail": "...", "code": "..."}}
        @endcode

        A client that returns error responses can also have a response without this text, for example from a proxy.

        @param response the API response hash

        @throw TABLEAU-API-ERROR if the response contains an error or has an error status
    */
    private checkResponse(hash<auto> response) {
        if (response.body.typeCode() == NT_HASH && response.body.error) {
            hash<auto> error = response.body.error;
            string err_msg = error.detail ?? error.summary ?? "Unknown error";
            if (error.code.val()) {
                err_msg = sprintf("%s (code: %s)", err_msg, error.code);
            }
            throw "TABLEAU-API-ERROR", err_msg, response.body;
        }
        if (response.status_code >= 400) {
            throw "TABLEAU-API-ERROR", sprintf("the response has the HTTP status %d", response.status_code),
                {"status_code": response.status_code, "body": response.body};
        }
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "datasources": True,
            "projects": True,
            "users": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "datasources": return getReferenceDatasources();
            case "projects": return getReferenceProjects();
            case "users": return getReferenceUsers();
        }
    }

    #! Returns available datasources for reference data
    private *list<hash<AllowedValueInfo>> getReferenceDatasources() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> datasources = fetchAllPages("datasources",
                "datasources.datasource");
            foreach hash<auto> ds in (datasources) {
                string display_name = ds.name ?? sprintf("Datasource %s", ds.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": ds.contentUrl ?? "",
                    "desc": sprintf("%s (ID: %s)", display_name, ds.id),
                    "value": ds.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available projects for reference data
    private *list<hash<AllowedValueInfo>> getReferenceProjects() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> projects = fetchAllPages("projects", "projects.project");
            foreach hash<auto> project in (projects) {
                string display_name = project.name ?? sprintf("Project %s", project.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": project.description ?? "",
                    "desc": sprintf("%s (ID: %s)", display_name, project.id),
                    "value": project.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> users = fetchAllPages("users", "users.user");
            foreach hash<auto> user in (users) {
                string display_name = user.name ?? sprintf("User %s", user.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": user.siteRole ?? "",
                    "desc": sprintf("%s - %s (ID: %s)", display_name,
                        user.siteRole ?? "", user.id),
                    "value": user.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private TableauRestClient::TableauRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof TableauRestClient::TableauRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"TableauRestClient::TableauRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        TableauRestClient::TableauRestClientIo r = cast<TableauRestClient::TableauRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof TableauRestClient::TableauRestConnection) {
                self.conn = cast<TableauRestClient::TableauRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *TableauRestClient::TableauRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace TableauDataProvider
