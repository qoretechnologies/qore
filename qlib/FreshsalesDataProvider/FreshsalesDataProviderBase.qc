# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FreshsalesDataProvider module definition

/*  FreshsalesDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshsalesDataProvider module
public namespace FreshsalesDataProvider {

#! Base class for Freshsales data providers
public class FreshsalesDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Freshsales data providers
        const BaseConstructorOptions = {
            "freshsalesrestclient": <DataProviderOptionInfo>{
                "display_name": "Freshsales REST client",
                "short_desc": "The FreshsalesRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo")),
                "desc": "The RestClientIo object to use for API calls",
            },
            "freshsalesrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Freshsales REST client options",
                "short_desc": "Options for creating a FreshsalesRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a FreshsalesRestClientIo object if one is not "
                    "provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls (async RestClientIo)
        RestClientIo::RestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *RestClientIo::RestClientIo active_poll_rest;

        #! The connection object, if applicable
        *FreshsalesRestClient::FreshsalesRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(FreshsalesRestClient::FreshsalesRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync(True);
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.freshsalesrestclient) {
            rest = copts.freshsalesrestclient;
        } else {
            hash<auto> client_opts = copts.freshsalesrestclient_options ?? {};
            rest = new FreshsalesRestClient::FreshsalesRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    RestClientIo::RestClientIo getRestClient() {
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
    *FreshsalesRestClient::FreshsalesRestConnection getConnection() {
        AutoLock al(rest_lock);
        return conn;
    }

    #! Makes a GET request to the Freshsales API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Freshsales API
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Freshsales API
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Freshsales API
    /** @return an empty hash on success (204 No Content)
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Reads successive pages from a GET endpoint
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit maximum records to return without a local filter. Zero skips the request in either case.
        @param where_cond optional local filter used to count matches while paging
        @param search_options search options that determine how many matches to collect with a local filter
        @return the records read. With a local filter, the caller receives whole pages, including nonmatching
        records, through the page that reaches the target or the end of the results.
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
            # "auto!": a caller's literal params may be narrowed, e.g. to hash<string, string> for {"q": "x"},
            # and adding the int "page" key would then raise RUNTIME-TYPE-ERROR
            hash<auto!> qparams = params ?? {};
            qparams.page = page;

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
            # Check if there are more pages via meta
            *int total_pages = response.meta.total_pages;
            if (!total_pages || page >= total_pages) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                hash<auto> response;
                switch (method) {
                    case "GET":
                        response = getActiveRestClient().restGet(path);
                        break;
                    case "POST":
                        response = getActiveRestClient().restPost(path, body);
                        break;
                    case "PUT":
                        response = getActiveRestClient().restPut(path, body);
                        break;
                    case "DELETE":
                        response = getActiveRestClient().restDel(path);
                        break;
                    default:
                        throw "FRESHSALES-ERROR", sprintf("unsupported HTTP method: %s", method);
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

    #! Returns an enriched error description that includes the Freshsales API error message if available
    /** Freshsales uses three distinct error envelopes depending on where the error originates:
        - Endpoint/validation: \c {"errors": {"code": &lt;status&gt;, "message": ["&lt;msg1&gt;", ...]}}
        - Malformed JSON at the gateway: \c {"status": &lt;status&gt;, "error": "..."}
        - Auth failure: \c {"login": "failed", "message": "Incorrect or expired API key"}

        The standard \c errors.message field is a list but may arrive as a scalar string. An
        accompanying numeric \c code is surfaced only when it differs from the HTTP status.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        auto body = arg.body;
        if (body.typeCode() != NT_HASH) {
            return desc;
        }

        *string msg;
        auto code_val;
        # Shape 1: nested errors.{code, message}
        if (body.errors.typeCode() == NT_HASH) {
            msg = formatFreshsalesMessage(body.errors.message);
            code_val = body.errors.code;
        } else {
            # Shape 2 / 3: top-level {status, error} or {login, message} — prefer error, then message
            msg = DataProvider::DataProviderErrorUtil::firstStringAt(body, ("error", "message"));
            code_val = body.status;
        }

        if (!msg.val()) {
            return desc;
        }
        if (code_val.typeCode() == NT_INT && code_val != arg.status_code) {
            desc += sprintf(": %s (code: %d)", msg, code_val);
        } else if (code_val.typeCode() == NT_STRING && code_val.val()) {
            desc += sprintf(": %s (code: %s)", msg, code_val);
        } else {
            desc += ": " + msg;
        }
        return desc;
    }

    #! Formats the \c errors.message field (string or list) into a single display string
    private *string formatFreshsalesMessage(auto msg) {
        switch (msg.typeCode()) {
            case NT_STRING:
                return msg.val() ? msg : NOTHING;
            case NT_LIST: {
                if (!msg) {
                    return NOTHING;
                }
                list<string> parts = ();
                foreach auto m in (msg) {
                    push parts, m.typeCode() == NT_STRING ? m : sprintf("%y", m);
                }
                return parts.size() == 1 ? parts[0] : "[" + join("; ", parts) + "]";
            }
        }
        return NOTHING;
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

    #! Returns supported reference data types
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "owners": True,
            "sales_accounts": True,
            "currencies": True,
            "deal_stages": True,
            "deal_pipelines": True,
            "deal_types": True,
            "deal_reasons": True,
            "deal_payment_statuses": True,
            "lead_sources": True,
            "campaigns": True,
            "territories": True,
            "industry_types": True,
            "business_types": True,
            "contact_statuses": True,
            "lifecycle_stages": True,
            "sales_activity_types": True,
            "sales_activity_outcomes": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type,
            *hash<auto> action_opts) {
        switch (type) {
            case "owners": return getReferenceOwners();
            case "sales_accounts": return getReferenceSalesAccounts();
            case "currencies": return getReferenceSelectorItems("currencies", "currencies");
            case "deal_stages": return getReferenceSelectorItems("deal_stages", "deal_stages");
            case "deal_pipelines":
                return getReferenceSelectorItems("deal_pipelines", "deal_pipelines");
            case "deal_types": return getReferenceSelectorItems("deal_types", "deal_types");
            case "deal_reasons": return getReferenceSelectorItems("deal_reasons", "deal_reasons");
            case "deal_payment_statuses":
                return getReferenceSelectorItems("deal_payment_statuses",
                    "deal_payment_statuses");
            case "lead_sources": return getReferenceSelectorItems("lead_sources", "lead_sources");
            case "campaigns": return getReferenceSelectorItems("campaigns", "campaigns");
            case "territories": return getReferenceSelectorItems("territories", "territories");
            case "industry_types":
                return getReferenceSelectorItems("industry_types", "industry_types");
            case "business_types":
                return getReferenceSelectorItems("business_types", "business_types");
            case "contact_statuses":
                return getReferenceSelectorItems("contact_statuses", "contact_statuses");
            case "lifecycle_stages":
                return getReferenceSelectorItems("lifecycle_stages", "lifecycle_stages");
            case "sales_activity_types":
                return getReferenceSelectorItems("sales_activity_types",
                    "sales_activity_types");
            case "sales_activity_outcomes":
                return getReferenceSelectorItems("sales_activity_outcomes",
                    "sales_activity_outcomes");
        }
    }

    #! Returns available owners/users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOwners() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("selector/owners");
            *list<hash<auto>> users = response.users;
            if (users) {
                foreach hash<auto> user in (users) {
                    string display = user.display_name ?? sprintf("User %d", user.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display,
                        "short_desc": user.email ?? "",
                        "value": int(user.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch owners reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available sales accounts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSalesAccounts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> filters = doGet("sales_accounts/filters");
            *list<hash<auto>> filter_list = filters.filters;
            if (filter_list) {
                list<hash<auto>> accounts = fetchAllPages(
                    "sales_accounts/view/" + string(filter_list[0].id), "sales_accounts",
                    NOTHING, 100);
                foreach hash<auto> account in (accounts) {
                    rv += <AllowedValueInfo>{
                        "display_name": account.name ?? sprintf("Account %d", account.id),
                        "value": int(account.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch sales accounts reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns reference data from a selector endpoint
    /** @param selector_path the selector endpoint path (e.g., \c "deal_stages")
        @param response_key the key in the response containing the list of items
        @return a list of allowed values from the selector
    */
    private *list<hash<AllowedValueInfo>> getReferenceSelectorItems(string selector_path,
            string response_key) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("selector/" + selector_path);
            *list<hash<auto>> items = response{response_key};
            if (items) {
                foreach hash<auto> item in (items) {
                    string display = item.name ?? sprintf("ID %d", item.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display,
                        "value": int(item.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch %s reference data: %s",
                selector_path, log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Converts create request fields to optional fields for update request types
    /** Makes all fields non-required and converts non-optional types to their or-nothing variants.
        Used by update request data types to derive fields from create request data types.
    */
    static hash<auto> makeFieldsOptional(hash<auto> fields) {
        hash<auto> or_nothing_map = {
            "string": StringOrNothingType,
            "softstring": SoftStringOrNothingType,
            "int": IntOrNothingType,
            "softint": SoftIntOrNothingType,
            "float": FloatOrNothingType,
            "softfloat": SoftFloatOrNothingType,
            "bool": BoolOrNothingType,
            "softbool": SoftBoolOrNothingType,
            "date": DateOrNothingType,
            "softdate": SoftDateOrNothingType,
        };
        return map {$1.key: $1.value + {
            "required": False,
        } + (or_nothing_map{$1.value.type.getName()}
            ? {"type": or_nothing_map{$1.value.type.getName()}} : {})},
            fields.pairIterator();
    }

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                parts += sprintf("%s=%s", encode_url(key, True),
                    encode_url(string(val), True));
            }
        }
        return parts.join("&");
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
        *RestClientIo::RestClientIo cur_rest = rest;
        *RestClientIo::RestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private RestClientIo::RestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof RestClientIo::RestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"RestClientIo::RestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        RestClientIo::RestClientIo r = cast<RestClientIo::RestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof FreshsalesRestClient::FreshsalesRestConnection) {
                self.conn = cast<FreshsalesRestClient::FreshsalesRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *RestClientIo::RestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace FreshsalesDataProvider
