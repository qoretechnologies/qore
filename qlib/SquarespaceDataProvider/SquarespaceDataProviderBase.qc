# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SquarespaceDataProvider module definition

/*  SquarespaceDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SquarespaceDataProvider module
public namespace SquarespaceDataProvider {

#! Base class for Squarespace data providers
public class SquarespaceDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! The request header with the idempotency key
        /** @since SquarespaceDataProvider 1.7
        */
        const IdempotencyKeyHeader = "Idempotency-Key";

        #! Base constructor options for Squarespace data providers
        const BaseConstructorOptions = {
            "squarespacerestclient": <DataProviderOptionInfo>{
                "display_name": "Squarespace REST client",
                "short_desc": "The SquarespaceRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("SquarespaceRestClient::SquarespaceRestClientIo")),
                "desc": "The `SquarespaceRestClientIo` object to use for API calls",
            },
            "squarespacerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Squarespace REST client options",
                "short_desc": "Options for creating a SquarespaceRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `SquarespaceRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        SquarespaceRestClient::SquarespaceRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *SquarespaceRestClient::SquarespaceRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *SquarespaceRestClient::SquarespaceRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(SquarespaceRestClient::SquarespaceRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(SquarespaceRestClient::SquarespaceRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.squarespacerestclient) {
            rest = copts.squarespacerestclient;
        } else {
            hash<auto> client_opts = copts.squarespacerestclient_options ?? {};
            rest = new SquarespaceRestClient::SquarespaceRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    SquarespaceRestClient::SquarespaceRestClientIo getRestClient() {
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
    *SquarespaceRestClient::SquarespaceRestConnection getConnection() {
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
        *SquarespaceRestClient::SquarespaceRestClientIo cur_rest = rest;
        *SquarespaceRestClient::SquarespaceRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Squarespace API
    /** @param path the API path
        @param params optional query parameters
        @return the response body

        @throw SQUARESPACE-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Squarespace API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw SQUARESPACE-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a POST request with an idempotency key to the Squarespace API
    /** The request has the header @ref IdempotencyKeyHeader with a new key.  Squarespace requires it to create an order
        and to adjust stock quantities, and performs the requests with the same key only once: a request that is sent
        again after a transport error or a rate limit error has the key of the first attempt.

        @param path the API path
        @param body the request body
        @return the response body

        @throw SQUARESPACE-API-ERROR if the response indicates an error

        @see https://developers.squarespace.com/commerce-apis/idempotency-key

        @since SquarespaceDataProvider 1.7
    */
    hash<auto> doPostOnce(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body, {IdempotencyKeyHeader: generateIdempotencyKey()});
    }

    #! Makes a PUT request to the Squarespace API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw SQUARESPACE-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! A product or child identifier must select exactly one path segment
    static string productPathId(string id) {
        if (!trim(id).val() || id == "." || id == ".." || id =~ /[\s\/\\?#%]/) {
            throw "INVALID-REQUEST", "Expected a nonempty product, image or variant ID";
        }
        return encode_url(id, True);
    }

    #! Makes a DELETE request to the Squarespace API
    /** @param path the API path
        @return the response body

        @throw SQUARESPACE-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches all pages from a GET endpoint using cursor-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters (used only on the first request)
        @param limit optional maximum number of results to return
        @param where_cond optional local filter conditions; when provided, pagination stops once enough matching
        records have been collected
        @param search_options optional search options used with \a where_cond to determine the target record count
        @return a list of all result records

        @note Squarespace pagination: the cursor is in @c response.pagination.nextPageCursor.
        The cursor parameter cannot be combined with other filter params (modifiedAfter/modifiedBefore),
        so on subsequent pages only the cursor parameter is used.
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
        *string cursor;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            hash<auto> qparams;
            if (cursor) {
                # On subsequent pages, use ONLY the cursor parameter
                qparams = {
                    "cursor": cursor,
                };
            } else {
                # On the first request, use all provided params
                qparams = params ?? {};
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
            cursor = response.pagination.nextPageCursor;
            if (!cursor) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page_num);
        }
        return results;
    }

    #! Generates a unique key for use as an idempotency key
    /** @return a UUID string, or, without the \c uuid module, 32 random hexadecimal digits

        @since SquarespaceDataProvider 1.7 the \c uuid module is not required
    */
    static string generateIdempotencyKey() {
%ifdef NoUuid
        return get_random_bytes(16).toHex();
%else
        return UUID::get();
%endif
    }

    #! Formats a date/time value to ISO 8601 UTC format for Squarespace API
    /** @param dt the date/time value
        @return the formatted date string in ISO 8601 UTC format

        @throw SQUARESPACE-DATE-ERROR the value is a duration
    */
    static string formatDateTime(date dt) {
        # it would become a date near 1970
        if (!dt.absolute()) {
            throw "SQUARESPACE-DATE-ERROR", sprintf("a date is required; the value is a duration: %y", dt);
        }
        return gmtime(dt).format("YYYY-MM-DDTHH:mm:SS.ms") + "Z";
    }

    #! Returns the given request body with the values of the given fields in ISO 8601 UTC format
    /** @param req the request body
        @param fields the names of date fields; a field that has no date value is not changed

        @return the request body for Squarespace

        @since SquarespaceDataProvider 1.7
    */
    static hash<auto> formatDates(hash<auto> req, softlist<string> fields) {
        foreach string field in (fields) {
            if (req{field}.typeCode() == NT_DATE) {
                req{field} = formatDateTime(req{field});
            }
        }
        return req;
    }

    #! Returns the query parameters for the records that were modified in a range of time
    /** @param after the start of the range, if any
        @param before the end of the range, if any
        @param both if the service accepts only a range with a start and an end, as it does for orders; then the range
        ends now if it has no end, and starts in 1970 if it has no start

        @return the parameters; no value if there is neither a start nor an end
    */
    static *hash<auto> getModifiedParams(*date after, *date before, bool both = False) {
        if (both && exists after && !exists before) {
            # a range must not end before its start, which can be in the future
            before = max(now_us(), after + 1ms);
        } else if (both && exists before && !exists after) {
            after = 1970-01-01Z;
        }
        hash<auto> params;
        if (exists after) {
            params.modifiedAfter = formatDateTime(after);
        }
        if (exists before) {
            params.modifiedBefore = formatDateTime(before);
        }
        return params;
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param hdr optional request headers, the same for each attempt
        @return the response body hash

        Squarespace API responses are JSON objects with the result data directly in the body.
        Error responses use HTTP status codes (400, 404, etc.) with body like:
        @code
        {"type": "INVALID_REQUEST_ERROR", "subtype": "...", "message": "..."}
        @endcode

        @throw SQUARESPACE-API-ERROR if the response indicates an error
        @throw SQUARESPACE-ERROR if the HTTP method is not supported
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "SQUARESPACE-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING,
                    hdr);

                checkResponse(response);
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries, hdr && hdr{IdempotencyKeyHeader}.val())) {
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
        @param replay_safe whether doPostOnce() supplied a stable idempotency key
        @return True if the request should be retried
    */
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries,
            bool replay_safe) {
        if (!RestClientIo::RestClientIo::canRepeatRequest(method, ex, replay_safe)) {
            return False;
        }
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

    #! Checks the Squarespace API response for errors
    /** @param response the API response hash

        Squarespace uses HTTP status codes for errors (400, 404, etc.) with body like:
        @code
        {"type": "INVALID_REQUEST_ERROR", "subtype": "INVALID_STRING_VALUE", "message": "..."}
        @endcode

        @throw SQUARESPACE-API-ERROR if the response indicates an error (non-2xx status)
    */
    private checkResponse(hash<auto> response) {
        int status_code = response.status_code ?? 200;
        if (status_code >= 200 && status_code < 300) {
            return;
        }
        string err_msg;
        if (response.body.message.val()) {
            err_msg = response.body.message;
        } else if (response.body.type.val()) {
            err_msg = response.body.type;
            if (response.body.subtype.val()) {
                err_msg += sprintf(": %s", response.body.subtype);
            }
        } else {
            err_msg = sprintf("HTTP %d error", status_code);
        }
        throw "SQUARESPACE-API-ERROR", err_msg, response.body;
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "products": True,
            "store_pages": True,
            "orders": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "products": return getReferenceProducts();
            case "store_pages": return getReferenceStorePages();
            case "orders": return getReferenceOrders();
        }
    }

    #! Returns available products for reference data
    private *list<hash<AllowedValueInfo>> getReferenceProducts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(ProductsApiVersion + "/commerce/products");
            if (response.products) {
                foreach hash<auto> product in (response.products) {
                    string display_name = product.name ?? sprintf("Product %s", product.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %s)", display_name, product.id),
                        "value": product.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available store pages for reference data
    private *list<hash<AllowedValueInfo>> getReferenceStorePages() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(OrdersApiVersion + "/commerce/store_pages");
            if (response.storePages) {
                foreach hash<auto> page in (response.storePages) {
                    string display_name = page.title ?? sprintf("Store Page %s", page.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %s)", display_name, page.id),
                        "value": page.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available orders for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOrders() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(OrdersApiVersion + "/commerce/orders");
            if (response.result) {
                foreach hash<auto> order in (response.result) {
                    string display_name = sprintf("Order #%s", order.orderNumber ?? order.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %s)", display_name, order.id),
                        "value": order.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private SquarespaceRestClient::SquarespaceRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof SquarespaceRestClient::SquarespaceRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"SquarespaceRestClient::SquarespaceRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        SquarespaceRestClient::SquarespaceRestClientIo r =
            cast<SquarespaceRestClient::SquarespaceRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof SquarespaceRestClient::SquarespaceRestConnection) {
                self.conn = cast<SquarespaceRestClient::SquarespaceRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *SquarespaceRestClient::SquarespaceRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace SquarespaceDataProvider
