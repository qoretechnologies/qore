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
        @return the response body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a PATCH request to the Keap API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Keap API
    /** @param path the API path
        @return the response body

        @throw KEAP-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches all pages from a GET endpoint using offset-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @param extra_qs optional URL-encoded query arguments appended to each page request
        @return a list of all result records
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params,
            *int limit, *string extra_qs, *hash<auto> where_cond, *hash<auto> search_options,
            *hash<string, AbstractDataField> record_type, *code<hash<auto>(hash<auto>)> transform) {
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
        *string page_token;
        int page_count = 0;
        hash<string, bool> seen_tokens = {};
        int page_size = (limit && limit < DefaultPageSize) ? limit : DefaultPageSize;
        while (True) {
            hash qparams = cast<hash>(params ?? {});
            if (page_token.val()) {
                qparams.page_token = page_token;
            } else {
                qparams.offset = offset;
            }
            qparams.limit = page_size;
            string url = path;
            url += "?" + buildQueryString(qparams);
            if (extra_qs) {
                url += "&" + extra_qs;
            }
            hash<auto> response = doRestRequest("GET", url);
            list<auto> page_recs = response{result_key} ?? ();
            if (page_recs) {
                results += page_recs;
                if (where_cond && target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(page_recs, where_cond,
                        record_type, transform);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!where_cond && target > 0 && results.size() >= target) {
                results = results[0..target - 1];
                break;
            }
            if (response.next_page_token.val()) {
                page_token = string(response.next_page_token);
                AbstractDataProvider::checkPaginationProgress(\seen_tokens, "tok:" + page_token, ++page_count);
                continue;
            }
            if (exists response.count) {
                int total = int(response.count);
                if (results.size() >= total) {
                    break;
                }
                if (!page_recs.size()) {
                    throw "PAGINATION-ERROR", sprintf("Keap API returned an empty page for %s while count=%d > "
                        "collected=%d; cannot determine next offset", path, total, results.size());
                }
                offset += page_recs.size();
                if (offset >= total) {
                    break;
                }
                AbstractDataProvider::checkPaginationProgress(\seen_tokens, "off:" + string(offset), ++page_count);
                continue;
            }
            if (!page_recs || page_recs.size() < page_size) {
                break;
            }
            offset += page_recs.size();
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, "off:" + string(offset), ++page_count);
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body hash

        Keap API error responses contain a "message" or "error" field at the top level:
        @code
        {"message": "...", "status_code": 400}
        @endcode

        @throw KEAP-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "KEAP-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                checkResponse(response);
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(ex, \retries)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Checks if a request should be retried
    /** @param ex the exception info
        @param retries reference to retry counter
        @return True if the request should be retried
    */
    private bool retryRequest(hash<ExceptionInfo> ex, reference<int> retries) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()) {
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
            if (exists val) {
                parts += sprintf("%s=%s", key, encode_url(string(val), True));
            }
        }
        return parts.join("&");
    }

    #! Checks the Keap API response for errors
    /** @param response the API response hash

        Keap returns errors as:
        @code
        {"message": "Error description", "status_code": 400}
        @endcode
        or:
        @code
        {"error": "error_type", "error_description": "..."}
        @endcode

        @throw KEAP-API-ERROR if the response contains errors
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
            hash<auto> response = doGet("contacts", {"limit": DefaultPageSize});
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
            hash<auto> response = doGet("companies", {"limit": DefaultPageSize});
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
            hash<auto> response = doGet("tags", {"limit": DefaultPageSize});
            if (response.tags) {
                foreach hash<auto> tag in (response.tags) {
                    string display_name = tag.name ?? sprintf("Tag %d", tag.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": tag.category.name ?? "",
                        "desc": sprintf("%s (ID: %d)", display_name, tag.id),
                        "value": string(tag.id),
                    };
                }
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
            hash<auto> response = doGet("opportunities", {"limit": DefaultPageSize});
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
            hash<auto> response = doGet("users", {"limit": DefaultPageSize});
            if (response.users) {
                foreach hash<auto> user in (response.users) {
                    string display_name = trim(sprintf("%s %s",
                        user.given_name ?? "", user.family_name ?? ""));
                    if (!display_name.val()) {
                        display_name = user.email_address
                            ?? sprintf("User %d", user.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": user.email_address ?? "",
                        "desc": sprintf("%s (ID: %d)", display_name, user.id),
                        "value": string(user.id),
                    };
                }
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
            hash<auto> response = doGet("setting/pipeline");
            if (response.stages) {
                foreach hash<auto> stage in (response.stages) {
                    string display_name = stage.name ?? sprintf("Stage %d", stage.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %d)", display_name, stage.id),
                        "value": string(stage.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Transforms a contact response from API format to user-friendly format
    /** Extracts primary email from <tt>email_addresses</tt> array into <tt>email</tt> field,
        and primary phone from <tt>phone_numbers</tt> array into <tt>phone1</tt> field
    */
    static hash<auto> transformContactResponse(hash<auto> contact) {
        # hash<auto!>: the contact may be narrowed (ex: hash<string, list<hash<string, string>>>); adding the
        # extracted fields would throw
        hash<auto!> result = contact;
        # Extract primary email from email_addresses array
        if (contact.email_addresses.size()) {
            result.email = contact.email_addresses[0].email;
        }
        remove result.email_addresses;
        # Extract primary phone from phone_numbers array
        if (contact.phone_numbers.size()) {
            result.phone1 = contact.phone_numbers[0].number;
        }
        remove result.phone_numbers;
        return result;
    }

    #! Formats a date for Keap API parameters (ISO 8601)
    static string formatDateTime(date dt) {
        return dt.format("YYYY-MM-DDTHH:mm:SS.msZ");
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
        *LoggerInterface l = logger;
        if (Logger::LoggerWrapper::mayGiveLoggerTo(r, l, self)) {
            Logger::LoggerWrapper::setLoggerOf(r, l, self);
        }
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof KeapRestClient::KeapRestConnection) {
                self.conn = cast<KeapRestClient::KeapRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *KeapRestClient::KeapRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry);
    }
}

} # namespace KeapDataProvider
