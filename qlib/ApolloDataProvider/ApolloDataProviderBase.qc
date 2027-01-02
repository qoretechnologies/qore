# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ApolloDataProvider module definition

/*  ApolloDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ApolloDataProvider module
public namespace ApolloDataProvider {

#! Base class for Apollo data providers
public class ApolloDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "PATCH": True,
            "DELETE": False,
        };

        #! Base constructor options for Apollo data providers
        const BaseConstructorOptions = {
            "apollorestclient": <DataProviderOptionInfo>{
                "display_name": "Apollo REST client",
                "short_desc": "The ApolloRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("ApolloRestClient::ApolloRestClientIo")),
                "desc": "The `ApolloRestClientIo` object to use for API calls",
            },
            "apollorestclient_options": <DataProviderOptionInfo>{
                "display_name": "Apollo REST client options",
                "short_desc": "Options for creating an ApolloRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating an `ApolloRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        ApolloRestClient::ApolloRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *ApolloRestClient::ApolloRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *ApolloRestClient::ApolloRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(ApolloRestClient::ApolloRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(ApolloRestClient::ApolloRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.apollorestclient) {
            rest = copts.apollorestclient;
        } else {
            hash<auto> client_opts = copts.apollorestclient_options ?? {};
            rest = new ApolloRestClient::ApolloRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    ApolloRestClient::ApolloRestClientIo getRestClient() {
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
    *ApolloRestClient::ApolloRestConnection getConnection() {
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
        *ApolloRestClient::ApolloRestClientIo cur_rest = rest;
        *ApolloRestClient::ApolloRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Apollo API
    /** @param path the API path
        @param params optional query parameters
        @return the response body

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Apollo API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Sends Apollo POST parameters in the query without a JSON body
    hash<auto> doPostQuery(string path, hash<auto> params) {
        return doRestRequest("POST", path, NOTHING, params);
    }

    #! Makes a PUT request to the Apollo API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a PATCH request to the Apollo API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Apollo API
    /** @param path the API path
        @return the response body

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Makes a POST-based search request to the Apollo API
    /** @param path the API path for the search endpoint
        @param body the request body with search criteria
        @param result_key the key in the response containing the result list
        @param limit optional maximum number of results to return
        @return a list of all result records

        Apollo search endpoints use POST with page/per_page in the request body.

        @throw APOLLO-API-ERROR if the response indicates an error
    */
    list<hash<auto>> doPostSearch(string path, hash<auto> body, string result_key, *int limit) {
        return fetchAllPagesPost(path, result_key, body, limit);
    }

    #! Fetches all pages from a GET endpoint using page-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @param extra_qs optional URL-encoded query arguments appended to each page request
        @param where_cond optional local filter conditions; when provided, pagination stops once enough matching
        records have been collected
        @param search_options optional search options used with \a where_cond to determine the target record count
        @return a list of all result records

        Apollo GET search endpoints use <tt>page</tt> and <tt>per_page</tt> query parameters
        for pagination.
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params,
            *int limit, *string extra_qs, *hash<auto> where_cond, *hash<auto> search_options) {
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
        int page_size = (limit && limit < DefaultPageSize) ? limit : DefaultPageSize;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            hash qparams = cast<hash>(params ?? {});
            qparams.page = page;
            qparams.per_page = page_size;
            string url = path;
            url += "?" + buildQueryString(qparams);
            if (extra_qs) {
                url += "&" + extra_qs;
            }
            hash<auto> response = doRestRequest("GET", url);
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
            if (exists response.pagination.total_pages) {
                if (page >= int(response.pagination.total_pages)) {
                    break;
                }
            } else if (!response{result_key} || response{result_key}.size() < page_size) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }
        return results;
    }

    #! Fetches all pages from a POST-based search endpoint using page-based pagination
    /** @param path the API path for the search endpoint
        @param result_key the key in the response containing the result list
        @param body optional request body with search criteria
        @param limit optional maximum number of results to return
        @param where_cond optional local filter conditions; when provided, pagination stops once enough matching
        records have been collected
        @param search_options optional search options used with \a where_cond to determine the target record count
        @return a list of all result records

        Apollo search endpoints use POST requests with <tt>page</tt> and <tt>per_page</tt> parameters
        in the request body for pagination.
    */
    list<hash<auto>> fetchAllPagesPost(string path, string result_key, *hash<auto> body,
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
        int page_size = (limit && limit < DefaultPageSize) ? limit : DefaultPageSize;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            # "auto!": a caller's literal body may be narrowed, e.g. to hash<string, string> for {"q": "x"},
            # and adding the int "page" key would then raise RUNTIME-TYPE-ERROR
            hash<auto!> request_body = body ?? {};
            request_body.page = page;
            request_body.per_page = page_size;
            hash<auto> response = doRestRequest("POST", path, request_body);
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
            if (exists response.pagination.total_pages) {
                if (page >= int(response.pagination.total_pages)) {
                    break;
                }
            } else if (!response{result_key} || response{result_key}.size() < page_size) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param params optional query parameters
        @return the response body hash

        Apollo API error responses contain an "error" field at the top level:
        @code
        {"error": "..."}
        @endcode

        @throw APOLLO-API-ERROR if the response indicates an error
        @throw APOLLO-ERROR if the HTTP method is not supported
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING,
            *hash<auto> params = NOTHING) {
        # Keep the endpoint separate for retry classification.
        string query = params ? buildQueryString(params) : "";
        string url = query ? path + "?" + query : path;
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "APOLLO-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, url, send_body ? body : NOTHING);

                checkResponse(response);
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                # Search reads are repeatable. Enrichment and match requests can spend credits.
                bool read_only = method == "POST" && inlist(path, (
                    "accounts/search", "contacts/search", "mixed_companies/search", "mixed_people/api_search"));
                if (retryRequest(ex, \retries, method, read_only)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    /** @param ex the exception info
        @param retries reference to retry counter
        @param method the HTTP method
        @param read_only True if the request is safe to repeat (for example, a read-only POST search)
        @return True if the request should be retried
    */
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries, string method,
            bool read_only = False) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex, read_only)) {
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
    /** @param params the hash of query parameters
        @return the URL-encoded query string
    */
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (val.typeCode() == NT_LIST) {
                foreach auto item in (val) {
                    parts += encode_url(key + "[]", True) + "=" + encode_url(string(item), True);
                }
            } else if (exists val) {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Checks the Apollo API response for errors
    /** @param response the API response hash

        Apollo returns errors as:
        @code
        {"error": "Error description"}
        @endcode

        @throw APOLLO-API-ERROR if the response contains errors
    */
    private checkResponse(hash<auto> response) {
        if (response.body.error) {
            string err_msg = response.body.error;
            throw "APOLLO-API-ERROR", err_msg, response.body;
        }
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "contacts": True,
            "accounts": True,
            "deals": True,
            "users": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "contacts": return getReferenceContacts();
            case "accounts": return getReferenceAccounts();
            case "deals": return getReferenceDeals();
            case "users": return getReferenceUsers();
        }
    }

    #! Returns available contacts for reference data
    /** Apollo contacts are fetched via POST to <tt>contacts/search</tt> */
    private *list<hash<AllowedValueInfo>> getReferenceContacts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doPost("contacts/search", {"per_page": 100});
            if (response.contacts) {
                foreach hash<auto> contact in (response.contacts) {
                    string display_name = trim(sprintf("%s %s",
                        contact.first_name ?? "", contact.last_name ?? ""));
                    if (!display_name.val()) {
                        display_name = contact.email
                            ?? sprintf("Contact %s", contact.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": contact.email ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, contact.id),
                        "value": string(contact.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available accounts for reference data
    /** Apollo accounts are fetched via POST to <tt>accounts/search</tt> */
    private *list<hash<AllowedValueInfo>> getReferenceAccounts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doPost("accounts/search", {"per_page": 100});
            if (response.accounts) {
                foreach hash<auto> account in (response.accounts) {
                    string display_name = account.name
                        ?? sprintf("Account %s", account.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": account.domain ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, account.id),
                        "value": string(account.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available deals for reference data
    /** Apollo deals/opportunities are fetched via GET from <tt>opportunities/search</tt> */
    private *list<hash<AllowedValueInfo>> getReferenceDeals() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("opportunities/search");
            if (response.opportunities) {
                foreach hash<auto> deal in (response.opportunities) {
                    string display_name = deal.name
                        ?? sprintf("Deal %s", deal.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": deal.status ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, deal.id),
                        "value": string(deal.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available users for reference data
    /** Apollo users are fetched via GET from <tt>users/search</tt> */
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("users/search");
            if (response.users) {
                foreach hash<auto> user in (response.users) {
                    string display_name = trim(sprintf("%s %s",
                        user.first_name ?? "", user.last_name ?? ""));
                    if (!display_name.val()) {
                        display_name = user.email
                            ?? sprintf("User %s", user.id);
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
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Formats a date for Apollo API parameters (ISO 8601)
    static string formatDateTime(date dt) {
        return dt.format("YYYY-MM-DDTHH:mm:SS.msZ");
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private ApolloRestClient::ApolloRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof ApolloRestClient::ApolloRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"ApolloRestClient::ApolloRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        ApolloRestClient::ApolloRestClientIo r = cast<ApolloRestClient::ApolloRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof ApolloRestClient::ApolloRestConnection) {
                self.conn = cast<ApolloRestClient::ApolloRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *ApolloRestClient::ApolloRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace ApolloDataProvider
