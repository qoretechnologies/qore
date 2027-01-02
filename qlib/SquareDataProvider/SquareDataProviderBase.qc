# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SquareDataProvider module definition

/*  SquareDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SquareDataProvider module
public namespace SquareDataProvider {

#! Base class for Square data providers
public class SquareDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Base constructor options for Square data providers
        const BaseConstructorOptions = {
            "squarerestclient": <DataProviderOptionInfo>{
                "display_name": "Square REST client",
                "short_desc": "The SquareRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("SquareRestClient::SquareRestClientIo")),
                "desc": "The `SquareRestClientIo` object to use for API calls",
            },
            "squarerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Square REST client options",
                "short_desc": "Options for creating a SquareRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `SquareRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        SquareRestClient::SquareRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *SquareRestClient::SquareRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *SquareRestClient::SquareRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(SquareRestClient::SquareRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(SquareRestClient::SquareRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.squarerestclient) {
            rest = copts.squarerestclient;
        } else {
            hash<auto> client_opts = copts.squarerestclient_options ?? {};
            rest = new SquareRestClient::SquareRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    SquareRestClient::SquareRestClientIo getRestClient() {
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
    *SquareRestClient::SquareRestConnection getConnection() {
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
        *SquareRestClient::SquareRestClientIo cur_rest = rest;
        *SquareRestClient::SquareRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Makes a GET request to the Square API
    /** @param path the API path (relative to /v2)
        @param params optional query parameters
        @return the response body

        @throw SQUARE-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Square API
    /** @param path the API path (relative to /v2)
        @param body the request body
        @return the response body

        @throw SQUARE-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body, bool replay_safe = False) {
        return doRestRequest("POST", path, body, replay_safe);
    }

    #! Makes a PUT request to the Square API
    /** @param path the API path (relative to /v2)
        @param body the request body
        @return the response body

        @throw SQUARE-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Square API
    /** @param path the API path (relative to /v2)
        @return the response body

        @throw SQUARE-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches all pages from a GET endpoint using cursor-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @return a list of all result records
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
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> qparams = params ?? {};
            if (cursor) {
                qparams.cursor = cursor;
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
            cursor = response.cursor;
            if (!cursor) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page_num);
        }
        return results;
    }

    #! Fetches all pages from a POST search endpoint using cursor-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param body the request body (cursor will be added automatically)
        @param limit optional maximum number of results to return
        @return a list of all result records
    */
    list<hash<auto>> fetchAllPagesPost(string path, string result_key, hash<auto> body, *int limit,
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
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> req_body = body;
            if (cursor) {
                req_body.cursor = cursor;
            }
            hash<auto> response = doPost(path, req_body, True);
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
            cursor = response.cursor;
            if (!cursor) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, cursor, ++page_num);
        }
        return results;
    }

    #! Generates a UUID for use as an idempotency key
    /** @return a UUID string

        @throw SQUARE-DEPENDENCY-ERROR if the uuid module is not available
    */
    static string generateIdempotencyKey() {
%ifdef NoUuid
        throw "SQUARE-DEPENDENCY-ERROR", "the uuid module is required to generate idempotency keys";
%else
        return UUID::get();
%endif
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @param replay_safe whether the request is safe to replay on transient failures
        @return the response body hash

        Square API responses are flat JSON objects with the result data directly in the body.
        Error responses contain an "errors" array at the top level:
        @code{.json}
        {"errors": [{"category": "...", "code": "...", "detail": "..."}]}
        @endcode

        @throw SQUARE-ERROR if an unsupported HTTP method is requested
        @throw SQUARE-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING, bool replay_safe = False) {
        int retries = 0;
        bool safe = replay_safe || (method == "POST" && body.typeCode() == NT_HASH
            && body.idempotency_key.typeCode() == NT_STRING && trim(body.idempotency_key).val());
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "SQUARE-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                checkResponse(response);
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries, safe)) {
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
        @param replay_safe True if the request is read-only or carries a stable idempotency key
        @return True if the request should be retried
    */
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries,
            bool replay_safe = False) {
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex, replay_safe)) {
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

    #! Checks the Square API response for errors
    /** @param response the API response hash

        Square returns errors as:
        @code{.json}
        {"errors": [{"category": "INVALID_REQUEST_ERROR", "code": "NOT_FOUND", "detail": "..."}]}
        @endcode

        @throw SQUARE-API-ERROR if the response contains errors
    */
    private checkResponse(hash<auto> response) {
        if (response.body.errors) {
            list<auto> errors = response.body.errors;
            if (errors.size() > 0) {
                string err_msg;
                foreach hash<auto> error in (errors) {
                    if (err_msg.val()) {
                        err_msg += "; ";
                    }
                    err_msg += error.detail ?? error.code ?? "Unknown error";
                    if (error.field.val()) {
                        err_msg += sprintf(" (field: %s)", error.field);
                    }
                }
                throw "SQUARE-API-ERROR", err_msg, response.body;
            }
        }
    }

    #! Fetches all location IDs for the current merchant
    /** @return a list of location ID strings
    */
    list<string> getLocationIds() {
        hash<auto> response = doGet("locations");
        list<string> rv = ();
        if (response.locations) {
            foreach hash<auto> loc in (response.locations) {
                rv += loc.id;
            }
        }
        return rv;
    }

    #! Fetches the first location ID for the current merchant
    /** @return the first location ID, or throws if none found

        @throw SQUARE-ERROR no locations found
    */
    string getFirstLocationId() {
        list<string> locs = getLocationIds();
        if (!locs) {
            throw "SQUARE-ERROR", "no locations found for this merchant";
        }
        return locs[0];
    }

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "bookings": True,
            "customers": True,
            "customer_groups": True,
            "invoices": True,
            "locations": True,
            "orders": True,
            "payments": True,
            "refunds": True,
            "team_members": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "bookings": return getReferenceBookings();
            case "customers": return getReferenceCustomers();
            case "customer_groups": return getReferenceCustomerGroups();
            case "invoices": return getReferenceInvoices();
            case "locations": return getReferenceLocations();
            case "orders": return getReferenceOrders();
            case "payments": return getReferencePayments();
            case "refunds": return getReferenceRefunds();
            case "team_members": return getReferenceTeamMembers();
        }
    }

    #! Returns available locations for reference data
    private *list<hash<AllowedValueInfo>> getReferenceLocations() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("locations");
            if (response.locations) {
                foreach hash<auto> loc in (response.locations) {
                    string display_name = loc.name ?? sprintf("Location %s", loc.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": loc.status ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, loc.id),
                        "value": loc.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available customers for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCustomers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("customers");
            if (response.customers) {
                foreach hash<auto> customer in (response.customers) {
                    string display_name;
                    if (customer.company_name.val()) {
                        display_name = customer.company_name;
                    } else {
                        display_name = trim(sprintf("%s %s",
                            customer.given_name ?? "", customer.family_name ?? ""));
                    }
                    if (!display_name.val()) {
                        display_name = sprintf("Customer %s", customer.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer.email_address ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, customer.id),
                        "value": customer.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }
    #! Returns available customer groups for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCustomerGroups() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("customers/groups");
            if (response.groups) {
                foreach hash<auto> group in (response.groups) {
                    rv += <AllowedValueInfo>{
                        "display_name": group.name ?? sprintf("Group %s", group.id),
                        "short_desc": "",
                        "desc": sprintf("%s (ID: %s)", group.name ?? "Group", group.id),
                        "value": group.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available payments for reference data
    private *list<hash<AllowedValueInfo>> getReferencePayments() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("payments");
            if (response.payments) {
                foreach hash<auto> payment in (response.payments) {
                    string display_name = sprintf("%s %s",
                        payment.amount_money.currency ?? "USD",
                        payment.amount_money.amount ?? "0");
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": payment.status ?? "",
                        "desc": sprintf("%s - %s (ID: %s)", display_name,
                            payment.status ?? "", payment.id),
                        "value": payment.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available refunds for reference data
    private *list<hash<AllowedValueInfo>> getReferenceRefunds() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("refunds");
            if (response.refunds) {
                foreach hash<auto> refund in (response.refunds) {
                    string display_name = sprintf("%s %s",
                        refund.amount_money.currency ?? "USD",
                        refund.amount_money.amount ?? "0");
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": refund.status ?? "",
                        "desc": sprintf("%s - %s (ID: %s)", display_name,
                            refund.status ?? "", refund.id),
                        "value": refund.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available invoices for reference data
    private *list<hash<AllowedValueInfo>> getReferenceInvoices() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            string location_id = getFirstLocationId();
            hash<auto> response = doGet("invoices", {"location_id": location_id});
            if (response.invoices) {
                foreach hash<auto> invoice in (response.invoices) {
                    string display_name = invoice.invoice_number
                        ?? sprintf("Invoice %s", invoice.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": invoice.status ?? "",
                        "desc": sprintf("%s - %s (ID: %s)", display_name,
                            invoice.status ?? "", invoice.id),
                        "value": invoice.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available orders for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOrders() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<string> location_ids = getLocationIds();
            if (!location_ids) {
                return rv;
            }
            hash<auto> body = {
                "location_ids": location_ids,
                "limit": DefaultPageSize,
            };
            hash<auto> response = doPost("orders/search", body, True);
            if (response.orders) {
                foreach hash<auto> order in (response.orders) {
                    string display_name = sprintf("Order %s", order.id);
                    if (order.total_money) {
                        display_name = sprintf("%s %s - %s",
                            order.total_money.currency ?? "USD",
                            order.total_money.amount ?? "0",
                            order.state ?? "");
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": order.state ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, order.id),
                        "value": order.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available bookings for reference data
    private *list<hash<AllowedValueInfo>> getReferenceBookings() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("bookings", {"limit": DefaultPageSize});
            if (response.bookings) {
                foreach hash<auto> booking in (response.bookings) {
                    string display_name = sprintf("Booking %s", booking.id);
                    if (booking.start_at) {
                        display_name = sprintf("%s - %s", booking.start_at, booking.status ?? "");
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": booking.status ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, booking.id),
                        "value": booking.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Returns available team members for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTeamMembers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doPost("team-members/search", {}, True);
            if (response.team_members) {
                foreach hash<auto> member in (response.team_members) {
                    string display_name = trim(sprintf("%s %s",
                        member.given_name ?? "", member.family_name ?? ""));
                    if (!display_name.val()) {
                        display_name = sprintf("Member %s", member.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": member.status ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, member.id),
                        "value": member.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
        }
        return rv;
    }

    #! Formats a date for Square API parameters (RFC 3339)
    static string formatDateTimeSquare(date dt) {
        return dt.format("YYYY-MM-DDTHH:mm:SS.msZ");
    }

    #! Formats a date for Square API date-only parameters (YYYY-MM-DD)
    static string formatDateSquare(date dt) {
        return dt.format("YYYY-MM-DD");
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private SquareRestClient::SquareRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof SquareRestClient::SquareRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"SquareRestClient::SquareRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        SquareRestClient::SquareRestClientIo r = cast<SquareRestClient::SquareRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof SquareRestClient::SquareRestConnection) {
                self.conn = cast<SquareRestClient::SquareRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *SquareRestClient::SquareRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace SquareDataProvider
