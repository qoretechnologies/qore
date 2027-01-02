# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FreshBooksDataProvider module definition

/*  FreshBooksDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! Base class for FreshBooks data providers
public class FreshBooksDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Reusable account_id field definition for data types
        const AccountIdField = {
            "account_id": {
                "type": StringType,
                "display_name": "Account ID",
                "short_desc": "FreshBooks account ID",
                "desc": "The FreshBooks account ID for accounting endpoints",
                "required": True,
            },
        };

        #! Reusable business_id field definition for data types
        const BusinessIdField = {
            "business_id": {
                "type": StringType,
                "display_name": "Business ID",
                "short_desc": "FreshBooks business ID",
                "desc": "The FreshBooks business ID for time tracking endpoints",
                "required": True,
            },
        };

        #! Reusable account_id search option
        const AccountIdSearchOption = {
            "account_id": <DataProviderOptionInfo>{
                "display_name": "Account ID",
                "short_desc": "FreshBooks account ID",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The FreshBooks account ID for accounting endpoints",
                "required": True,
            },
        };

        #! Reusable business_id search option
        const BusinessIdSearchOption = {
            "business_id": <DataProviderOptionInfo>{
                "display_name": "Business ID",
                "short_desc": "FreshBooks business ID",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The FreshBooks business ID for time tracking endpoints",
                "required": True,
            },
        };

        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Base constructor options for FreshBooks data providers
        const BaseConstructorOptions = {
            "freshbooksrestclient": <DataProviderOptionInfo>{
                "display_name": "FreshBooks REST client",
                "short_desc": "The FreshBooksRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("FreshBooksRestClient::FreshBooksRestClientIo")),
                "desc": "The `FreshBooksRestClientIo` object to use for API calls",
            },
            "freshbooksrestclient_options": <DataProviderOptionInfo>{
                "display_name": "FreshBooks REST client options",
                "short_desc": "Options for creating a FreshBooksRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `FreshBooksRestClientIo` object if one is not provided "
                    "directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls
        FreshBooksRestClient::FreshBooksRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *FreshBooksRestClient::FreshBooksRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *FreshBooksRestClient::FreshBooksRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(FreshBooksRestClient::FreshBooksRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(FreshBooksRestClient::FreshBooksRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.freshbooksrestclient) {
            rest = copts.freshbooksrestclient;
        } else {
            hash<auto> client_opts = copts.freshbooksrestclient_options ?? {};
            rest = new FreshBooksRestClient::FreshBooksRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    FreshBooksRestClient::FreshBooksRestClientIo getRestClient() {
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
    *FreshBooksRestClient::FreshBooksRestConnection getConnection() {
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
        *FreshBooksRestClient::FreshBooksRestClientIo cur_rest = rest;
        *FreshBooksRestClient::FreshBooksRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Returns the accounting API path for the given or configured account
    /** @param path the path suffix (e.g., "/users/clients")
        @param account_id the account ID for this request; if not set, the account ID configured in the REST client
        is used; the REST client is never modified, so concurrent requests for different accounts do not interfere
        with each other

        @return the full path (e.g., "/accounting/account/ABC123/users/clients")

        @throw FRESHBOOKS-ERROR no account ID given and none configured in the REST client
    */
    string accountPath(string path, *string account_id) {
        return sprintf("/accounting/account/%s%s",
            getId("account_id", account_id, getActiveRestClient().getAccountId()), path);
    }

    #! Returns the time tracking API path for the given or configured business
    /** @param path the path suffix (e.g., "/services")
        @param business_id the business ID for this request; if not set, the business ID configured in the REST
        client is used; the REST client is never modified, so concurrent requests for different businesses do not
        interfere with each other

        @return the full path (e.g., "/timetracking/business/123456/services")

        @throw FRESHBOOKS-ERROR no business ID given and none configured in the REST client
    */
    string businessPath(string path, *string business_id) {
        return sprintf("/timetracking/business/%s%s",
            getId("business_id", business_id, getActiveRestClient().getBusinessId()), path);
    }

    #! Returns the comments API path for the given or configured business
    /** @param path the path suffix (e.g., "/service/7")
        @param business_id the business ID for this request; if not set, the business ID configured in the REST
        client is used; the REST client is never modified, so concurrent requests for different businesses do not
        interfere with each other

        @return the full path (e.g., "/comments/business/123456/service/7")

        @throw FRESHBOOKS-ERROR no business ID given and none configured in the REST client

        @since FreshBooksDataProvider 1.5
    */
    string commentsPath(string path, *string business_id) {
        return sprintf("/comments/business/%s%s",
            getId("business_id", business_id, getActiveRestClient().getBusinessId()), path);
    }

    #! Returns the events API path for the given or configured account
    /** @param path the path suffix (e.g., "/events/callbacks")
        @param account_id the account ID for this request; if not set, the account ID configured in the REST client
        is used

        @return the full path (e.g., "/events/account/ABC123/events/callbacks")

        @throw FRESHBOOKS-ERROR no account ID given and none configured in the REST client
    */
    string eventsPath(string path, *string account_id) {
        return sprintf("/events/account/%s%s",
            getId("account_id", account_id, getActiveRestClient().getAccountId()), path);
    }

    #! Returns the ID given for a request, or the ID configured in the REST client, if any
    /** @throw FRESHBOOKS-ERROR neither ID is set
    */
    private static string getId(string name, *string req_id, *string client_id) {
        if (req_id.val()) {
            return req_id;
        }
        if (client_id.val()) {
            return client_id;
        }
        throw "FRESHBOOKS-ERROR", sprintf("no %s was provided in the request, and none is configured in the REST "
            "client", name);
    }

    #! Makes a GET request to the FreshBooks API
    /** @param path the API path
        @param params optional query parameters
        @return the unwrapped response result

        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the FreshBooks API
    /** @param path the API path
        @param body the request body
        @return the unwrapped response result

        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the FreshBooks API
    /** @param path the API path
        @param body the request body
        @return the unwrapped response result

        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the FreshBooks API
    /** @param path the API path
        @return the unwrapped response result

        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the unwrapped response result from the FreshBooks response envelope

        The FreshBooks response envelope for accounting/timetracking endpoints is:
        @code
        {"response": {"result": { ... }}}
        @endcode

        This method unwraps the envelope and returns the contents of \c result.
        For endpoints that do not use the envelope (e.g., /auth/api/v1/...), the
        raw response body is returned.

        @throw FRESHBOOKS-ERROR if an unsupported HTTP method is requested
        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "FRESHBOOKS-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                # Check for rate limiting (response header names are lowercase in RestClientIo); there is no wait
                # while a data provider requests example data in this thread (see
                # DataProviderRetryUtil::runWithoutRetries())
                if (response.headers."x-ratelimit-remaining" == "0" && !DataProviderRetryUtil::retriesSuppressed()) {
                    *string reset = response.headers."retry-after";
                    if (reset.val()) {
                        int reset_secs = reset.toInt();
                        if (reset_secs > 0 && reset_secs <= 60) {
                            # Wait for rate limit reset (up to 60 seconds)
                            waitForRateLimit(seconds(reset_secs));
                        }
                    }
                }

                checkResponse(response);

                # Unwrap the FreshBooks response envelope
                # Accounting/timetracking endpoints return:
                #   {"response": {"result": { ... }}}
                # Auth endpoints return:
                #   {"response": { ... }} (no "result" wrapper)
                if (response.body.response.result) {
                    return response.body.response.result;
                } else if (response.body.response) {
                    return response.body.response;
                }
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(ex, \retries, method)) {
                    continue;
                }
                rethrow;
            }
        }
    }

    #! Waits before a request is made again or its response is returned because of the rate limit of the API
    /** Called after a rate-limited response (HTTP 429) before the request is made again, and after a response that
        reports the rate limit exhausted before the response is returned; not called while retries are suppressed
        (see @ref DataProvider::DataProviderRetryUtil::runWithoutRetries() "runWithoutRetries()").
        A subclass can override it, for example a test that records the waits instead of waiting.

        @param delay the time to wait
    */
    private waitForRateLimit(date delay) {
        usleep(delay);
    }

    #! Checks if a request should be retried
    /** @param ex the exception info
        @param retries reference to retry counter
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
            # Wait before retrying rate-limited requests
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

    #! Checks the FreshBooks API response for errors
    /** @param response the API response hash

        The FreshBooks API returns errors in the response envelope:
        @code
        {"response": {"errors": [{"errno": 1012, "field": "...", "message": "...", "object": "..."}]}}
        @endcode

        @throw FRESHBOOKS-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Check for errors in the FreshBooks response envelope
        if (response.body.response.errors) {
            list<auto> errors = response.body.response.errors;
            if (errors.size() > 0) {
                string err_msg;
                foreach hash<auto> error in (errors) {
                    if (err_msg.val()) {
                        err_msg += "; ";
                    }
                    err_msg += error.message ?? "Unknown error";
                    if (error.field.val()) {
                        err_msg += sprintf(" (field: %s)", error.field);
                    }
                }
                throw "FRESHBOOKS-API-ERROR", err_msg, response.body.response;
            }
        }
    }

    #! Helper method to get client options from constructor options
    static *hash<auto> getClientOptions(*hash<auto> copts) {
        if (!copts) {
            return;
        }
        hash<auto> rv;
        foreach string key in (keys copts.freshbooksrestclient_options) {
            rv{key} = copts.freshbooksrestclient_options{key};
        }
        return rv;
    }

    #! Removes the account_id from a request hash and returns it
    /** The account ID must be passed to @ref accountPath() so that it is used for the current request only; the
        shared REST client is never modified

        @param req a reference to the request hash; the \c account_id key is removed from the hash

        @return the account ID from the request, if any; if not set, the account ID configured in the REST client is
        used by @ref accountPath()
    */
    private *string getAccountIdFromReq(reference<auto> req) {
        return FreshBooksDataProviderBase::removeId(\req, "account_id");
    }

    #! Removes the business_id from a request hash and returns it
    /** The business ID must be passed to @ref businessPath() so that it is used for the current request only; the
        shared REST client is never modified

        @param req a reference to the request hash; the \c business_id key is removed from the hash

        @return the business ID from the request, if any; if not set, the business ID configured in the REST client
        is used by @ref businessPath()
    */
    private *string getBusinessIdFromReq(reference<auto> req) {
        return FreshBooksDataProviderBase::removeId(\req, "business_id");
    }

    #! Removes the given ID key from a request hash and returns its value, if any
    private static *string removeId(reference<auto> req, string key) {
        if (req.typeCode() != NT_HASH) {
            return;
        }
        auto id = remove req{key};
        return id.val() ? id.toString() : NOTHING;
    }

    #! Returns an ID that a request must have, URL-encoded
    /** @param name the name of the option with the ID, for the text of the exception
        @param id the ID in the request, if any

        @return the ID without leading and trailing whitespace, URL-encoded

        @throw FRESHBOOKS-ERROR there is no ID, it has only whitespace, or it has neither a letter nor a digit

        @since FreshBooksDataProvider 1.5
    */
    private static string getPathId(string name, *string id) {
        string rv = trim(id ?? "");
        if (!rv) {
            throw "FRESHBOOKS-ERROR", sprintf("%s is required; the request has no value for it", name);
        }
        if (rv !~ /[[:alnum:]]/) {
            throw "FRESHBOOKS-ERROR", sprintf("%s is not valid; an ID has letters or digits", name);
        }
        return encode_url(rv, True);
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        @ref getReferenceData()
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "accounts": True,
            "businesses": True,
            "categories": True,
            "clients": True,
            "invoices": True,
            "expenses": True,
            "estimates": True,
            "items": True,
            "payments": True,
            "services": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        # use the account/business IDs from the action options for this call only, if provided
        *string account_id = action_opts.account_id.val() ? action_opts.account_id.toString() : NOTHING;
        *string business_id = action_opts.business_id.val() ? action_opts.business_id.toString() : NOTHING;
        switch (type) {
            case "accounts": return getReferenceAccounts();
            case "businesses": return getReferenceBusinesses();
            case "categories": return getReferenceCategories(account_id);
            case "clients": return getReferenceClients(account_id);
            case "invoices": return getReferenceInvoices(account_id);
            case "expenses": return getReferenceExpenses(account_id);
            case "estimates": return getReferenceEstimates(account_id);
            case "items": return getReferenceItems(account_id);
            case "payments": return getReferencePayments(account_id);
            case "services": return getReferenceServices(business_id);
        }
    }

    #! Returns available accounts for reference data (from /auth/api/v1/users/me)
    private *list<hash<AllowedValueInfo>> getReferenceAccounts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/auth/api/v1/users/me");
            if (response.business_memberships) {
                foreach hash<auto> membership in (response.business_memberships) {
                    *string account_id = membership.business.account_id;
                    if (!account_id) {
                        continue;
                    }
                    string display_name = membership.business.name
                        ?? sprintf("Account %s", account_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": sprintf("Account ID: %s", account_id),
                        "desc": sprintf("%s (Account ID: %s)", display_name, account_id),
                        "value": account_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available businesses for reference data (from /auth/api/v1/users/me)
    private *list<hash<AllowedValueInfo>> getReferenceBusinesses() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/auth/api/v1/users/me");
            if (response.business_memberships) {
                foreach hash<auto> membership in (response.business_memberships) {
                    *string business_id = string(membership.business.id);
                    if (!business_id) {
                        continue;
                    }
                    string display_name = membership.business.name
                        ?? sprintf("Business %s", business_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": sprintf("Business ID: %s", business_id),
                        "desc": sprintf("%s (Business ID: %s)", display_name, business_id),
                        "value": business_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available expense categories for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCategories(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/expenses/categories", account_id));
            if (response.categories) {
                foreach hash<auto> category in (response.categories) {
                    string display_name = category.category ?? sprintf("Category %s", category.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": category.subcategory ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, category.id),
                        "value": category.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available clients for reference data
    private *list<hash<AllowedValueInfo>> getReferenceClients(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/users/clients", account_id));
            if (response.clients) {
                foreach hash<auto> client in (response.clients) {
                    string display_name;
                    if (client.organization.val()) {
                        display_name = client.organization;
                    } else {
                        display_name = trim(sprintf("%s %s", client.fname ?? "", client.lname ?? ""));
                    }
                    if (!display_name.val()) {
                        display_name = sprintf("Client %s", client.id);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": client.email ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, client.id),
                        "value": client.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available invoices for reference data
    private *list<hash<AllowedValueInfo>> getReferenceInvoices(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/invoices/invoices", account_id));
            if (response.invoices) {
                foreach hash<auto> invoice in (response.invoices) {
                    string display_name = invoice.invoice_number
                        ?? sprintf("Invoice %s", invoice.id);
                    string customer = invoice.current_organization ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, customer, invoice.id),
                        "value": invoice.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available expenses for reference data
    private *list<hash<AllowedValueInfo>> getReferenceExpenses(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/expenses/expenses", account_id));
            if (response.expenses) {
                foreach hash<auto> expense in (response.expenses) {
                    string display_name = expense.notes
                        ?? sprintf("Expense %s", expense.id);
                    string category = expense.category_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": category,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, category, expense.id),
                        "value": expense.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available estimates for reference data
    private *list<hash<AllowedValueInfo>> getReferenceEstimates(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/estimates/estimates", account_id));
            if (response.estimates) {
                foreach hash<auto> estimate in (response.estimates) {
                    string display_name = estimate.estimate_number
                        ?? sprintf("Estimate %s", estimate.id);
                    string customer = estimate.current_organization ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, customer, estimate.id),
                        "value": estimate.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available items for reference data
    private *list<hash<AllowedValueInfo>> getReferenceItems(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/items/items", account_id));
            if (response.items) {
                foreach hash<auto> item in (response.items) {
                    string display_name = item.name ?? sprintf("Item %s", item.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": item.description ?? "",
                        "desc": sprintf("%s (ID: %s)", display_name, item.id),
                        "value": item.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available payments for reference data
    private *list<hash<AllowedValueInfo>> getReferencePayments(*string account_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(accountPath("/payments/payments", account_id));
            if (response.payments) {
                foreach hash<auto> payment in (response.payments) {
                    string display_name = sprintf("Payment %s", payment.paymentid ?? payment.id);
                    string short_desc = payment.type ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": short_desc,
                        "desc": sprintf("%s (ID: %s)", display_name, payment.id),
                        "value": payment.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available services for reference data
    private *list<hash<AllowedValueInfo>> getReferenceServices(*string business_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(businessPath("/services", business_id));
            if (response.services) {
                foreach hash<auto> service in (response.services) {
                    string display_name = service.name ?? sprintf("Service %s", service.id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": service.billable ? "Billable" : "Non-billable",
                        "desc": sprintf("%s (ID: %s)", display_name, service.id),
                        "value": service.id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private FreshBooksRestClient::FreshBooksRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof FreshBooksRestClient::FreshBooksRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"FreshBooksRestClient::FreshBooksRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        FreshBooksRestClient::FreshBooksRestClientIo r = cast<FreshBooksRestClient::FreshBooksRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof FreshBooksRestClient::FreshBooksRestConnection) {
                self.conn = cast<FreshBooksRestClient::FreshBooksRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *FreshBooksRestClient::FreshBooksRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace FreshBooksDataProvider
