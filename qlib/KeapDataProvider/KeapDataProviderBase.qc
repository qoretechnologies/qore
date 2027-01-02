# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KeapDataProvider module definition

/*  KeapDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! Base class for Keap data providers
public class KeapDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "PATCH": True,
            "DELETE": False,
        };

        #! The filter that finds a user by the email address
        const UserFilters = {
            "email": <KeapFilterInfo>{"name": "email", "fields": ("email_addresses.email",)},
        };

        #! Base constructor options for Keap data providers
        const BaseConstructorOptions = {
            "keaprestclient": <DataProviderOptionInfo>{
                "display_name": "Keap REST client",
                "short_desc": "The KeapRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("KeapRestClient::KeapRestClientIo")),
                "desc": "The `KeapRestClientIo` object to use for API calls",
            },
            "keaprestclient_options": <DataProviderOptionInfo>{
                "display_name": "Keap REST client options",
                "short_desc": "Options for creating a KeapRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `KeapRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        KeapRestClient::KeapRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *KeapRestClient::KeapRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *KeapRestClient::KeapRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(KeapRestClient::KeapRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.keaprestclient) {
            rest = copts.keaprestclient;
        } else {
            hash<auto> client_opts = copts.keaprestclient_options ?? {};
            rest = new KeapRestClient::KeapRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    KeapRestClient::KeapRestClientIo getRestClient() {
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
    *KeapRestClient::KeapRestConnection getConnection() {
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
        *KeapRestClient::KeapRestClientIo cur_rest = rest;
        *KeapRestClient::KeapRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Keap API
    /** @param path the API path
        @param params optional query parameters
        @return the response body, or an empty hash if there is no body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string query = buildQueryString(params ?? {});
        return doRestRequest("GET", query ? path + "?" + query : path);
    }

    #! Makes a POST request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body, or an empty hash if there is no body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body, or an empty hash if there is no body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a PATCH request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body, or an empty hash if there is no body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Keap API
    /** @param path the API path
        @return the response body, or an empty hash if there is no body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Reads a list page by page
    /** Each answer has a token for the next page, except the one with the last page

        @param path the API path
        @param result_key the key in the response containing the result list
        @param params the query parameters, which are the same for each page
        @param take gets the records of each page; it returns @ref False if the next page is not needed

        @since KeapDataProvider 1.7
    */
    private readPages(string path, string result_key, hash<auto> params, code<bool(list<auto>)> take) {
        hash<string, bool> seen_tokens = {};
        int page_count = 0;
        *string page_token;
        do {
            hash<auto> response = doGet(path, params + {"page_token": page_token});
            if (!take(response{result_key} ?? ())) {
                break;
            }
            page_token = response.next_page_token;
            if (page_token.val()) {
                AbstractDataProvider::checkPaginationProgress(\seen_tokens, "tok:" + page_token, ++page_count);
            }
        } while (page_token.val());
    }

    #! Fetches all pages from a GET endpoint
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @param read optional code that is called with each record and returns the one to use, or @ref nothing if the
        record is left out
        @param where_cond optional search conditions; the limit of the search options counts the matching records
        @param search_options optional search options with the limit and the offset
        @param record_type optional fields of the records for the search conditions

        @return a list of all result records
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params, *int limit,
            *code<*hash<auto>(hash<auto>)> read, *hash<auto> where_cond, *hash<auto> search_options,
            *hash<string, AbstractDataField> record_type) {
        *int target = where_cond ? AbstractDataProvider::getTargetRecordCount(search_options) : limit;
        if ((exists limit && limit == 0) || (exists target && target == 0)) {
            return ();
        }
        list<hash<auto>> results = ();
        int matched = 0;
        # a search can leave out records, so it reads whole pages
        int page_size = limit && limit < DefaultPageSize && !params.filter ? limit : DefaultPageSize;
        readPages(path, result_key, {"page_size": page_size} + params, bool sub (list<auto> records) {
            if (read) {
                records = select (map read($1), records), exists $1;
            }
            results += records;
            matched += where_cond
                ? AbstractDataProvider::countMatchingRecords(records, where_cond, record_type)
                : records.size();
            return !target || matched < target;
        });
        return !where_cond && target && results.size() > target ? results[0..target - 1] : results;
    }

    #! Returns the records of a list for the search options
    /** @param list_info the list
        @param path the path of the list if it is not its name
        @param where_cond the search conditions
        @param search_options the search options

        @throw SEARCH-OPTION-ERROR a search option has a value that Keap cannot search for

        @since KeapDataProvider 1.7
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchList(hash<KeapListInfo> list_info, string path,
            *hash<auto> where_cond, *hash<auto> search_options) {
        *hash<string, AbstractDataField> record_type = getRecordTypeImpl(search_options);
        *int limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        list<hash<auto>> records;
        if (list_info.id_option && search_options{list_info.id_option}) {
            records = exists limit && limit == 0
                ? ()
                : (getRecord(list_info, path, search_options{list_info.id_option}),);
        } else {
            records = fetchAllPages(path, list_info.name, {
                "filter": KeapQuery::getFilter(list_info.filters, search_options),
                "order_by": KeapQuery::getOrder(list_info, search_options.order_by, search_options.order_direction),
                "fields": list_info.fields ? list_info.fields.join(",") : NOTHING,
            }, limit, *hash<auto> sub (hash<auto> record) {
                return KeapQuery::matches(record, list_info.filters, search_options)
                    ? KeapRecords::read(list_info.name, record)
                    : NOTHING;
            }, where_cond, search_options, record_type);
        }
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            record_type);
    }

    #! Returns a single record of a list
    /** @param list_info the list
        @param path the path of the list
        @param id the ID of the record

        @since KeapDataProvider 1.7
    */
    private hash<auto> getRecord(hash<KeapListInfo> list_info, string path, string id) {
        return KeapRecords::read(list_info.name, doGet(path + "/" + id, {
            "fields": list_info.record_fields ? list_info.record_fields.join(",") : NOTHING,
        }));
    }

    #! Returns the ID of the user who signed in to the connection
    /** Keap gives the user of a sign-in without the ID that the user has in the account, so the user is found there by
        the email address.  The ID is looked up once for a connection

        @throw KEAP-USER-ERROR Keap does not tell which user of the account signed in

        @since KeapDataProvider 1.7
    */
    private string getOwnUserId() {
        KeapRestClient::KeapRestClientIo client = getActiveRestClient();
        *string id = client.getUserId();
        if (id) {
            return id;
        }
        string reason;
        try {
            hash<auto> info = doGet("oauth/connect/userinfo");
            if (info.email.val()) {
                hash<string, string> options = {"email": info.email};
                list<hash<auto>> users = fetchAllPages("users", "users", {
                    "filter": KeapQuery::getFilter(UserFilters, options),
                }, NOTHING, *hash<auto> sub (hash<auto> user) {
                    return KeapQuery::matches(user, UserFilters, options) ? user : NOTHING;
                });
                if (info.id.val()) {
                    # more than one user can have the address, and a user with another global ID is somebody else
                    list<hash<auto>> same = select users, $1.global_user_id == info.id;
                    users = same ? same : (select users, !$1.global_user_id.val());
                }
                if (users.size() == 1) {
                    id = string(users[0].id);
                    if (client != getActiveRestClient()) {
                        # the provider took over another client in the meantime, which can have another user
                        return getOwnUserId();
                    }
                    client.setUserId(id);
                    return id;
                }
                reason = sprintf("%d users of the account have the email address and the ID of the sign-in",
                    users.size());
            } else {
                reason = "the sign-in has no email address";
            }
        } catch (hash<ExceptionInfo> ex) {
            reason = sprintf("%s: %s", ex.err, ex.desc);
        }
        throw "KEAP-USER-ERROR", sprintf("Keap requires the user of a note, and the user of the connection cannot be "
            "found (%s); select the user in the field \"User ID\"", reason);
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param raw_headers the headers of a body that is sent as it is

        @return the response body hash, or an empty hash if there is no body

        Keap API error responses contain a "message" or "error" field at the top level:
        @code
        {"message": "...", "status_code": 400}
        @endcode

        @throw KEAP-ERROR for an unsupported HTTP method
        @throw KEAP-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING, *hash<auto> raw_headers) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "KEAP-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                KeapRestClient::KeapRestClientIo client = getActiveRestClient();
                hash<auto> response = raw_headers
                    ? client.restDoRawRequest(method, path, body, raw_headers)
                    : client.restDoRequest(method, path, send_body ? body : NOTHING);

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
    /** @param method the HTTP method
        @param ex the exception info
        @param retries reference to retry counter
        @return True if the request should be retried
    */
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries) {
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
        list<string> parts = ();
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Checks the Keap API response for errors
    /** @param response the API response hash

        The following examples show the contents of <tt>response.body</tt>.
        @code
        {"message": "Error description", "status_code": 400}
        @endcode
        or:
        @code
        {"error": "error_type", "error_description": "..."}
        @endcode

        @throw KEAP-API-ERROR if <tt>response.body.message</tt> or <tt>response.body.error</tt> is true
        in a boolean context
    */
    private checkResponse(hash<auto> response) {
        if (response.body.message) {
            throw "KEAP-API-ERROR", response.body.message, response.body;
        }
        if (response.body.error) {
            string err_msg = response.body.error;
            if (response.body.error_description.val()) {
                err_msg += sprintf(": %s", response.body.error_description);
            }
            throw "KEAP-API-ERROR", err_msg, response.body;
        }
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "contacts": True,
            "companies": True,
            "tags": True,
            "opportunities": True,
            "users": True,
            "stages": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "contacts": return getReferenceContacts();
            case "companies": return getReferenceCompanies();
            case "tags": return getReferenceTags();
            case "opportunities": return getReferenceOpportunities();
            case "users": return getReferenceUsers();
            case "stages": return getReferenceStages();
        }
    }

    #! Returns available contacts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceContacts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("contacts", {
                "fields": "id,given_name,family_name,email_addresses",
                "page_size": DefaultPageSize,
            });
            if (response.contacts) {
                foreach hash<auto> contact in (response.contacts) {
                    string display_name = trim(sprintf("%s %s",
                        contact.given_name ?? "", contact.family_name ?? ""));
                    if (!display_name.val()) {
                        display_name = contact.email_addresses[0].email
                            ?? sprintf("Contact %d", contact.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": contact.email_addresses[0].email ?? "",
                        "desc": sprintf("%s (ID: %d)", display_name, contact.id),
                        "value": string(contact.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available companies for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCompanies() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("companies", {"page_size": DefaultPageSize});
            if (response.companies) {
                foreach hash<auto> company in (response.companies) {
                    string display_name = company.company_name
                        ?? sprintf("Company %d", company.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %d)", display_name, company.id),
                        "value": string(company.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available tags for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTags() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            foreach hash<auto> tag in (fetchAllPages("tags", "tags")) {
                string display_name = tag.name ?? sprintf("Tag %d", tag.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": tag.category.name ?? "",
                    "desc": sprintf("%s (ID: %d)", display_name, tag.id),
                    "value": string(tag.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available opportunities for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOpportunities() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("opportunities", {"page_size": DefaultPageSize});
            if (response.opportunities) {
                foreach hash<auto> opp in (response.opportunities) {
                    string display_name = opp.opportunity_title
                        ?? sprintf("Opportunity %d", opp.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": opp.stage.name ?? "",
                        "desc": sprintf("%s (ID: %d)", display_name, opp.id),
                        "value": string(opp.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            foreach hash<auto> user in (fetchAllPages("users", "users")) {
                string display_name = trim(sprintf("%s %s",
                    user.given_name ?? "", user.family_name ?? ""));
                if (!display_name.val()) {
                    display_name = user.email_addresses[0].email
                        ?? sprintf("User %d", user.id);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": user.email_addresses[0].email ?? "",
                    "desc": sprintf("%s (ID: %d)", display_name, user.id),
                    "value": string(user.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available pipeline stages for reference data
    private *list<hash<AllowedValueInfo>> getReferenceStages() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            foreach hash<auto> stage in (fetchAllPages("opportunities/stages", "stages",
                    {"order_by": "stage_order asc"})) {
                string display_name = stage.name ?? sprintf("Stage %d", stage.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": "",
                    "desc": sprintf("%s (ID: %d)", display_name, stage.id),
                    "value": string(stage.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Formats a date for Keap API parameters (ISO 8601)
    static string formatDateTime(date dt) {
        return gmtime(dt).format("YYYY-MM-DDTHH:mm:SS.ms") + "Z";
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private KeapRestClient::KeapRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof KeapRestClient::KeapRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"KeapRestClient::KeapRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        KeapRestClient::KeapRestClientIo r = cast<KeapRestClient::KeapRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof KeapRestClient::KeapRestConnection) {
                self.conn = cast<KeapRestClient::KeapRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *KeapRestClient::KeapRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace KeapDataProvider
