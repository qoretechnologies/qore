# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KitDataProvider module definition

/*  KitDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KitDataProvider module
public namespace KitDataProvider {

#! Base class for Kit data providers
public class KitDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Base constructor options for Kit data providers
        const BaseConstructorOptions = {
            "kitrestclient": <DataProviderOptionInfo>{
                "display_name": "Kit REST client",
                "short_desc": "The KitRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("KitRestClient::KitRestClientIo")),
                "desc": "The `KitRestClientIo` object to use for API calls",
            },
            "kitrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Kit REST client options",
                "short_desc": "Options for creating a KitRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `KitRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        KitRestClient::KitRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *KitRestClient::KitRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *KitRestClient::KitRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(KitRestClient::KitRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(KitRestClient::KitRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.kitrestclient) {
            rest = copts.kitrestclient;
        } else {
            hash<auto> client_opts = copts.kitrestclient_options ?? {};
            rest = new KitRestClient::KitRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    KitRestClient::KitRestClientIo getRestClient() {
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
    *KitRestClient::KitRestConnection getConnection() {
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
        *KitRestClient::KitRestClientIo cur_rest = rest;
        *KitRestClient::KitRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Kit API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Kit API
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Kit API
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Kit API
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Reads records from a GET endpoint using cursor-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of records to return without a condition. Zero skips the request.
        @param where_cond optional condition used to count matches while reading pages
        @param search_options search options that determine how many matches to read when a condition is present
        @return the records read, including nonmatching records on the pages read for client-side filtering

        @throw PAGINATION-ERROR the server reports another page without a usable cursor
        @throw PAGINATION-CYCLE-ERROR the server repeats a cursor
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
        *string after_cursor;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> qparams = params ?? {};
            qparams.per_page = page_size;
            if (after_cursor) {
                qparams.after = after_cursor;
            }

            string url = path + "?" + buildQueryString(qparams);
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
            # Check for next page
            if (!response.pagination.has_next_page) {
                break;
            }
            after_cursor = response.pagination.end_cursor;
            if (!after_cursor) {
                throw "PAGINATION-ERROR", sprintf("Kit API returned has_next_page=True for %s "
                    "without a usable end_cursor", path);
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, after_cursor, ++page_num);
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "KIT-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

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
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries) {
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
    /** Uses minimal encoding to avoid double-encoding by the HTTP client.
        Only encodes characters that are unsafe in query string values.
    */
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                string sval = string(val);
                # Replace characters that must be encoded in query values
                sval = replace(sval, "%", "%25");
                sval = replace(sval, "&", "%26");
                sval = replace(sval, "=", "%3D");
                sval = replace(sval, "#", "%23");
                sval = replace(sval, "+", "%2B");
                sval = replace(sval, " ", "%20");
                parts += sprintf("%s=%s", key, sval);
            }
        }
        return parts.join("&");
    }

    #! Checks the Kit API response for errors
    private checkResponse(hash<auto> response) {
        if (response.body.errors) {
            string msg;
            if (response.body.errors.typeCode() == NT_LIST) {
                msg = (map $1.message, response.body.errors).join("; ");
            } else {
                msg = sprintf("%y", response.body.errors);
            }
            throw "KIT-API-ERROR", msg, response.body;
        } else if (response.body.error) {
            string msg = response.body.message ?? sprintf("%y", response.body.error);
            throw "KIT-API-ERROR", msg, response.body;
        }
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "subscribers": True,
            "tags": True,
            "custom_fields": True,
            "broadcasts": True,
            "forms": True,
            "sequences": True,
            "purchases": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "subscribers": return getReferenceSubscribers();
            case "tags": return getReferenceTags();
            case "custom_fields": return getReferenceCustomFields();
            case "broadcasts": return getReferenceBroadcasts();
            case "forms": return getReferenceForms();
            case "sequences": return getReferenceSequences();
            case "purchases": return getReferencePurchases();
        }
    }

    #! Returns available subscribers for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSubscribers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> sub_list = fetchAllPages("subscribers", "subscribers",
                NOTHING, 500);
            foreach hash<auto> subscriber in (sub_list) {
                string display_name = subscriber.first_name.val()
                    ? sprintf("%s (%s)", subscriber.first_name, subscriber.email_address)
                    : subscriber.email_address;
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": subscriber.email_address,
                    "desc": sprintf("%s (ID: %s)", display_name, subscriber.id),
                    "value": string(subscriber.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch subscribers reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available tags for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTags() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> tag_list = fetchAllPages("tags", "tags", NOTHING, 500);
            foreach hash<auto> tag in (tag_list) {
                rv += <AllowedValueInfo>{
                    "display_name": tag.name,
                    "short_desc": "",
                    "desc": sprintf("%s (ID: %s)", tag.name, tag.id),
                    "value": string(tag.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch tags reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available custom fields for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCustomFields() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> field_list = fetchAllPages("custom_fields", "custom_fields",
                NOTHING, 500);
            foreach hash<auto> field in (field_list) {
                rv += <AllowedValueInfo>{
                    "display_name": field.label ?? field.name,
                    "short_desc": field.key ?? "",
                    "desc": sprintf("%s (ID: %s)", field.label ?? field.name, field.id),
                    "value": string(field.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch custom_fields reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available broadcasts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceBroadcasts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> bc_list = fetchAllPages("broadcasts", "broadcasts",
                NOTHING, 500);
            foreach hash<auto> bc in (bc_list) {
                string display_name = bc.subject ?? sprintf("Broadcast %s", bc.id);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": "",
                    "desc": sprintf("%s (ID: %s)", display_name, bc.id),
                    "value": string(bc.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch broadcasts reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available forms for reference data
    private *list<hash<AllowedValueInfo>> getReferenceForms() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> form_list = fetchAllPages("forms", "forms", NOTHING, 500);
            foreach hash<auto> form in (form_list) {
                rv += <AllowedValueInfo>{
                    "display_name": form.name,
                    "short_desc": form.type ?? "",
                    "desc": sprintf("%s (ID: %s)", form.name, form.id),
                    "value": string(form.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch forms reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available purchases for reference data
    private *list<hash<AllowedValueInfo>> getReferencePurchases() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> purchase_list = fetchAllPages("purchases", "purchases",
                NOTHING, 500);
            foreach hash<auto> purchase in (purchase_list) {
                string display_name = sprintf("%s (%s)", purchase.transaction_id,
                    purchase.email_address);
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": purchase.email_address,
                    "desc": sprintf("%s (ID: %s)", display_name, purchase.id),
                    "value": string(purchase.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch purchases reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available sequences for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSequences() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> seq_list = fetchAllPages("sequences", "sequences",
                NOTHING, 500);
            foreach hash<auto> seq in (seq_list) {
                rv += <AllowedValueInfo>{
                    "display_name": seq.name,
                    "short_desc": "",
                    "desc": sprintf("%s (ID: %s)", seq.name, seq.id),
                    "value": string(seq.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch sequences reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private KitRestClient::KitRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof KitRestClient::KitRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"KitRestClient::KitRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        KitRestClient::KitRestClientIo r = cast<KitRestClient::KitRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof KitRestClient::KitRestConnection) {
                self.conn = cast<KitRestClient::KitRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *KitRestClient::KitRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace KitDataProvider
