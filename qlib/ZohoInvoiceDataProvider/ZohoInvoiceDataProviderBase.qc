# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInvoiceDataProvider module
public namespace ZohoInvoiceDataProvider {

#! Base class for Zoho Invoice data providers
public class ZohoInvoiceDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Organization ID field for the request types of the actions that take the organization
        const OrganizationIdField = {
            "organization_id": {
                "type": SoftStringOrNothingType,
                "display_name": "Organization",
                "short_desc": "Zoho Invoice organization ID",
                "desc": "The Zoho Invoice organization ID for this operation",
            },
        };

        #! The organization in the forms of the actions that create or update a record
        /** @since ZohoInvoiceDataProvider 1.6
        */
        const OrganizationOption = <ActionOptionInfo>{
            "display_name": "Organization",
            "short_desc": "Zoho Invoice organization",
            "type": AbstractDataProviderTypeMap."string",
            "required": True,
            "preselected": True,
            "ref_data": "organizations",
            "has_dependents": True,
            "on_change": ("refetch",),
        };

        #! Base constructor options for Zoho Invoice data providers
        const BaseConstructorOptions = {
            "zohoinvoicerestclient": <DataProviderOptionInfo>{
                "display_name": "Zoho Invoice REST client",
                "short_desc": "The ZohoInvoiceRestClientIo object",
                "type": AbstractDataProviderType::get(new Type("ZohoInvoiceRestClient::ZohoInvoiceRestClientIo")),
                "desc": "The `ZohoInvoiceRestClientIo` object to use for API calls",
            },
            "zohoinvoicerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Zoho Invoice REST client options",
                "short_desc": "Options for creating a ZohoInvoiceRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `ZohoInvoiceRestClientIo` object if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "subdomain": <DataProviderOptionInfo>{
                "display_name": "Sub domain",
                "short_desc": "Zoho subdomain",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Zoho subdomain for your account (zoho or zohocloud)",
                "default_value": ZohoInvoiceRestClient::ZohoInvoiceRestClientBase::DefaultSubdomain,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "zoho",
                        "desc": "Standard Zoho subdomain",
                    },
                    <AllowedValueInfo>{
                        "value": "zohocloud",
                        "desc": "Zoho Cloud subdomain",
                    },
                ),
            },
            "domain": <DataProviderOptionInfo>{
                "display_name": "Domain",
                "short_desc": "Zoho domain",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Zoho domain for your data center region",
                "default_value": ZohoInvoiceRestClient::ZohoInvoiceRestClientBase::DefaultDomain,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": ".com",
                        "desc": "United States / Global data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".eu",
                        "desc": "Europe data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".in",
                        "desc": "India data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".com.au",
                        "desc": "Australia data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".ca",
                        "desc": "Canada data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".sa",
                        "desc": "Saudi Arabia data center",
                    },
                    <AllowedValueInfo>{
                        "value": ".jp",
                        "desc": "Japan data center",
                    },
                ),
            },
        };
    }

    private {
        #! The REST client object for API calls
        ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *ZohoInvoiceRestClient::ZohoInvoiceRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *ZohoInvoiceRestClient::ZohoInvoiceRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.zohoinvoicerestclient) {
            rest = copts.zohoinvoicerestclient;
        } else {
            hash<auto> client_opts = copts.zohoinvoicerestclient_options ?? {};
            if (copts.subdomain) {
                client_opts.subdomain = copts.subdomain;
            }
            if (copts.domain) {
                client_opts.domain = copts.domain;
            }
            rest = new ZohoInvoiceRestClient::ZohoInvoiceRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    ZohoInvoiceRestClient::ZohoInvoiceRestClientIo getRestClient() {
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
    *ZohoInvoiceRestClient::ZohoInvoiceRestConnection getConnection() {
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
        *ZohoInvoiceRestClient::ZohoInvoiceRestClientIo cur_rest = rest;
        *ZohoInvoiceRestClient::ZohoInvoiceRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Returns the options of the form of an action that creates or updates a record
    /** The form has the fields of the type of the request, so the request takes each option of the form

        @param fields the definitions of the fields of the request without the organization

        @return the organization and an option for each field; a date and an ID are texts in the form

        @since ZohoInvoiceDataProvider 1.6
    */
    static hash<string, hash<ActionOptionInfo>> getActionOptions(hash<auto> fields) {
        hash<string, hash<ActionOptionInfo>> rv = {"organization_id": OrganizationOption};
        foreach hash<auto> i in (DataProviderActionCatalog::getActionOptionFromFields(fields).pairIterator()) {
            hash<ActionOptionInfo> option = i.value;
            if (option.required) {
                option.preselected = True;
            }
            if (option.desc == option.short_desc) {
                remove option.desc;
            }
            if (option.type instanceof QoreStringDataTypeBase || option.type.getBaseTypeCode() == NT_STRING) {
                option.type = AbstractDataProviderTypeMap{option.type.isOrNothingType() ? "*string" : "string"};
            }
            rv{i.key} = option;
        }
        return rv;
    }

    #! Removes the organization_id from a request hash and returns it
    /** Used by the providers that take organization_id from the action options; the organization ID must be
        passed to the request method (ex: @ref doGet()) so that it is used for the current request only; the shared
        REST client is never modified, so concurrent requests for different organizations do not interfere with
        each other

        @param req a reference to the request hash; the \c organization_id key is removed from the hash

        @return the organization ID from the request, if any
    */
    private *string getOrganizationIdFromReq(reference<auto> req) {
        if (req.typeCode() != NT_HASH) {
            return;
        }
        auto org_id = remove req.organization_id;
        return org_id.val() ? org_id.toString() : NOTHING;
    }

    #! Returns the organization ID for a request that must name one
    /** @param org_id the organization ID in the request, if any

        @return the organization ID in the request, or, if it has none, the one that is set in the REST client

        @throw ZOHOINVOICE-ERROR neither the request nor the REST client has an organization ID

        @since ZohoInvoiceDataProvider 1.4
    */
    private string getRequiredOrganizationId(*softstring org_id) {
        string rv = trim(org_id ?? "");
        if (!rv) {
            rv = trim(getActiveRestClient().getOrganizationId() ?? "");
        }
        if (!hasIdText(rv)) {
            throw "ZOHOINVOICE-ERROR", "organization_id is required: choose an organization";
        }
        return rv;
    }

    #! Returns the organization ID in the options of a search for records or of a request for reference data
    /** @param search_options the options of the search, or the values of the options in the form

        @return the organization ID without leading and trailing whitespace, or @ref nothing if the options have none;
        the one that is set in the REST client, if any, is used then

        @since ZohoInvoiceDataProvider 1.6
    */
    private static *string getSearchOrganizationId(*hash<auto> search_options) {
        string rv = trim(search_options.organization_id ?? "");
        return rv.val() ? rv : NOTHING;
    }

    #! Returns the ID of a record, URL-encoded
    /** @param name the name of the option with the ID, for the text of the exception
        @param id the ID, if any
        @param operation the name of the operation, for the text of the exception

        @return the ID without leading and trailing whitespace, URL-encoded

        @throw ZOHOINVOICE-ERROR there is no ID, or it has neither a letter nor a digit

        @since ZohoInvoiceDataProvider 1.4
    */
    private static string getPathId(string name, *softstring id, string operation) {
        string rv = trim(id ?? "");
        if (!ZohoInvoiceDataProviderBase::hasIdText(rv)) {
            throw "ZOHOINVOICE-ERROR", sprintf("%s is required for %s operation; an ID has letters or digits", name,
                operation);
        }
        return encode_url(rv, True);
    }

    #! Returns @ref True if the text can be an ID: it has an ASCII letter or a digit, and is not "0"
    private static bool hasIdText(string id) {
        return id && id =~ /[[:alnum:]]/;
    }

    #! Adds the organization_id query argument to the given path if an organization ID is given
    /** The REST client does not add its own organization ID to paths that already contain an
        \c organization_id query argument, so this overrides the client's organization ID for one request only

        @param path the API path, optionally with query arguments
        @param org_id the organization ID for this request; if not set, the path is returned unchanged, and the
        client adds its own organization ID, if any

        @return the path with the \c organization_id query argument, if applicable
    */
    static string addOrganizationId(string path, *string org_id) {
        if (org_id.val() && path !~ /organization_id=/) {
            path += (path =~ /\?/ ? "&" : "?") + "organization_id=" + encode_url(org_id, True);
        }
        return path;
    }

    #! Makes a GET request to the Zoho Invoice API
    /** @param path the API path
        @param params optional query parameters
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params, *string org_id) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", addOrganizationId(url, org_id));
    }

    #! Makes a POST request to the Zoho Invoice API
    /** @param path the API path
        @param body the request body
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body, *string org_id) {
        return doRestRequest("POST", addOrganizationId(path, org_id), body);
    }

    #! Makes a PUT request to the Zoho Invoice API
    /** @param path the API path
        @param body the request body
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body, *string org_id) {
        return doRestRequest("PUT", addOrganizationId(path, org_id), body);
    }

    #! Makes a DELETE request to the Zoho Invoice API
    /** @param path the API path
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path, *string org_id) {
        return doRestRequest("DELETE", addOrganizationId(path, org_id));
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body

        @throw ZOHOINVOICE-ERROR if an unsupported HTTP method is requested
        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "ZOHOINVOICE-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                # Check for rate limiting; there is no wait while a data provider requests example data in this thread
                # (see DataProviderRetryUtil::runWithoutRetries())
                if (response.headers."x-rate-limit-remaining" == "0" && !DataProviderRetryUtil::retriesSuppressed()) {
                    *string reset = response.headers."x-rate-limit-reset";
                    if (reset.val()) {
                        int reset_secs = reset.toInt();
                        if (reset_secs > 0 && reset_secs <= 60) {
                            # Wait for rate limit reset (up to 60 seconds)
                            waitForRateLimit(seconds(reset_secs));
                        }
                    }
                }

                checkResponse(response);
                return response.body;
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries)) {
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
            # Wait before retrying rate-limited requests
            waitForRateLimit(5s);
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

    #! Checks the Zoho Invoice API response for errors
    /** @param response the API response hash

        @throw ZOHOINVOICE-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Zoho Invoice API returns code and message in the body
        if (response.body.code.val() && response.body.code != 0) {
            string err_msg = response.body.message ?? "Unknown Zoho Invoice API error";
            throw "ZOHOINVOICE-API-ERROR", err_msg, response.body;
        }
    }

    #! Helper method to get client options from constructor options
    static *hash<auto> getClientOptions(*hash<auto> copts) {
        if (!copts) {
            return;
        }
        hash<auto> rv;
        if (copts.subdomain) {
            rv.subdomain = copts.subdomain;
        }
        if (copts.domain) {
            rv.domain = copts.domain;
        }
        foreach string key in (keys copts.zohoinvoicerestclient_options) {
            rv{key} = copts.zohoinvoicerestclient_options{key};
        }
        return rv;
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        @ref getReferenceData()
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "organizations": True,
            "contacts": True,
            "customers": True,
            "items": True,
            "currencies": True,
            "taxes": True,
            "projects": True,
            "invoices": True,
            "estimates": True,
            "expenses": True,
            "payments": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action; the records
        of the organization in \c organization_id are returned, or those of the organization of the REST client if
        there is none

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        *string org_id = ZohoInvoiceDataProviderBase::getSearchOrganizationId(action_opts);
        switch (type) {
            case "organizations": return getReferenceOrganizations();
            case "contacts": return getReferenceContacts(NOTHING, org_id);
            case "customers": return getReferenceContacts("customer", org_id);
            case "items": return getReferenceItems(org_id);
            case "currencies": return getReferenceCurrencies(org_id);
            case "taxes": return getReferenceTaxes(org_id);
            case "projects": return getReferenceProjects(org_id);
            case "invoices": return getReferenceInvoices(org_id);
            case "estimates": return getReferenceEstimates(org_id);
            case "expenses": return getReferenceExpenses(org_id);
            case "payments": return getReferencePayments(org_id);
        }
    }

    #! Returns available organizations for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOrganizations() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            # Note: /organizations endpoint doesn't require organization_id
            hash<auto> response = getActiveRestClient().restGet("/organizations");
            if (response.body.organizations) {
                foreach hash<auto> org in (response.body.organizations) {
                    string display_name = org.name ?? sprintf("Organization %s", org.organization_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": org.organization_id,
                        "desc": sprintf("%s (ID: %s)", display_name, org.organization_id),
                        "value": org.organization_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available contacts for reference data
    /** @param contact_type optional contact type filter ("customer")
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceContacts(*string contact_type, *string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (contact_type) {
                params.contact_type = contact_type;
            }
            hash<auto> response = doGet("/contacts", params, org_id);
            if (response.contacts) {
                foreach hash<auto> contact in (response.contacts) {
                    string display_name = contact.contact_name ?? sprintf("Contact %s", contact.contact_id);
                    string type_label = contact.contact_type == "customer" ? "Customer" : "Contact";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": type_label,
                        "desc": sprintf("%s (%s, ID: %s)", display_name, type_label, contact.contact_id),
                        "value": contact.contact_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available items for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceItems(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/items", NOTHING, org_id);
            if (response.items) {
                foreach hash<auto> item in (response.items) {
                    string display_name = item.name ?? sprintf("Item %s", item.item_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": item.sku ?? "",
                        "desc": sprintf("%s (SKU: %s, ID: %s)", display_name, item.sku ?? "N/A", item.item_id),
                        "value": item.item_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available currencies for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceCurrencies(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/settings/currencies", NOTHING, org_id);
            if (response.currencies) {
                foreach hash<auto> currency in (response.currencies) {
                    string display_name = sprintf("%s (%s)", currency.currency_name, currency.currency_code);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": currency.currency_code,
                        "desc": sprintf("%s - %s", currency.currency_code, currency.currency_name),
                        "value": currency.currency_code,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available taxes for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceTaxes(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/settings/taxes", NOTHING, org_id);
            if (response.taxes) {
                foreach hash<auto> tax in (response.taxes) {
                    string display_name = sprintf("%s (%s%%)", tax.tax_name, tax.tax_percentage);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": sprintf("%s%%", tax.tax_percentage),
                        "desc": sprintf("%s - %s%%", tax.tax_name, tax.tax_percentage),
                        "value": tax.tax_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available projects for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceProjects(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/projects", NOTHING, org_id);
            if (response.projects) {
                foreach hash<auto> project in (response.projects) {
                    string display_name = project.project_name ?? sprintf("Project %s", project.project_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": project.status ?? "",
                        "desc": sprintf("%s (Status: %s, ID: %s)", display_name, project.status ?? "N/A",
                            project.project_id),
                        "value": project.project_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available invoices for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceInvoices(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/invoices", NOTHING, org_id);
            if (response.invoices) {
                foreach hash<auto> invoice in (response.invoices) {
                    string display_name = invoice.invoice_number ?? sprintf("Invoice %s", invoice.invoice_id);
                    string customer = invoice.customer_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (Status: %s, ID: %s)", display_name, customer,
                            invoice.status ?? "N/A", invoice.invoice_id),
                        "value": invoice.invoice_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available estimates for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceEstimates(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/estimates", NOTHING, org_id);
            if (response.estimates) {
                foreach hash<auto> estimate in (response.estimates) {
                    string display_name = estimate.estimate_number ?? sprintf("Estimate %s", estimate.estimate_id);
                    string customer = estimate.customer_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (Status: %s, ID: %s)", display_name, customer,
                            estimate.status ?? "N/A", estimate.estimate_id),
                        "value": estimate.estimate_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available expenses for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferenceExpenses(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/expenses", NOTHING, org_id);
            if (response.expenses) {
                foreach hash<auto> expense in (response.expenses) {
                    string display_name = expense.description ?? sprintf("Expense %s", expense.expense_id);
                    string amount = expense.total ? sprintf("%s %s", expense.currency_code ?? "",
                        expense.total) : "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": amount,
                        "desc": sprintf("%s (%s, Status: %s, ID: %s)", display_name, amount,
                            expense.status ?? "N/A", expense.expense_id),
                        "value": expense.expense_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available payments for reference data
    /** @param org_id the organization ID for this request only; if not set, the client's organization ID is used
    */
    private *list<hash<AllowedValueInfo>> getReferencePayments(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("/customerpayments", NOTHING, org_id);
            list<auto> payments = response.customerpayments ?? response.payments ?? ();
            foreach hash<auto> payment in (payments) {
                string display_name = payment.payment_number ?? sprintf("Payment %s", payment.payment_id);
                string customer = payment.customer_name ?? "";
                string amount = payment.amount ? sprintf("%s %s", payment.currency_code ?? "",
                    payment.amount) : "";
                rv += <AllowedValueInfo>{
                    "display_name": display_name,
                    "short_desc": sprintf("%s - %s", customer, amount),
                    "desc": sprintf("%s - %s (%s, ID: %s)", display_name, customer, amount, payment.payment_id),
                    "value": payment.payment_id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private ZohoInvoiceRestClient::ZohoInvoiceRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof ZohoInvoiceRestClient::ZohoInvoiceRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"ZohoInvoiceRestClient::ZohoInvoiceRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        ZohoInvoiceRestClient::ZohoInvoiceRestClientIo r =
            cast<ZohoInvoiceRestClient::ZohoInvoiceRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof ZohoInvoiceRestClient::ZohoInvoiceRestConnection) {
                self.conn = cast<ZohoInvoiceRestClient::ZohoInvoiceRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *ZohoInvoiceRestClient::ZohoInvoiceRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace ZohoInvoiceDataProvider
