# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInventoryDataProvider module definition

/*  ZohoInventoryDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInventoryDataProvider module
public namespace ZohoInventoryDataProvider {

#! Base class for Zoho Inventory data providers
public class ZohoInventoryDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Supported request methods, mapped to @ref True if the request body is sent
        const RequestMethods = {
            "GET": False,
            "POST": True,
            "PUT": True,
            "DELETE": False,
        };

        #! Organization ID field for request types - added to all DPAT_API request types
        const OrganizationIdField = {
            "organization_id": {
                "type": SoftStringOrNothingType,
                "display_name": "Organization",
                "short_desc": "Zoho Inventory organization ID",
                "desc": "The Zoho Inventory organization ID for this operation",
            },
        };

        #! The organization in the forms of the actions that create or update a record
        /** @since ZohoInventoryDataProvider 1.6
        */
        const OrganizationOption = <ActionOptionInfo>{
            "display_name": "Organization",
            "short_desc": "Zoho Inventory organization",
            "type": AbstractDataProviderTypeMap."string",
            "required": True,
            "preselected": True,
            "ref_data": "organizations",
            "has_dependents": True,
            "on_change": ("refetch",),
        };

        #! Base constructor options for Zoho Inventory data providers
        const BaseConstructorOptions = {
            "zohoinventoryrestclient": <DataProviderOptionInfo>{
                "display_name": "Zoho Inventory REST client",
                "short_desc": "The ZohoInventoryRestClientIo object",
                "type": AbstractDataProviderType::get(new Type("ZohoInventoryRestClient::ZohoInventoryRestClientIo")),
                "desc": "The `ZohoInventoryRestClientIo` object to use for API calls",
            },
            "zohoinventoryrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Zoho Inventory REST client options",
                "short_desc": "Options for creating a ZohoInventoryRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `ZohoInventoryRestClientIo` object if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "subdomain": <DataProviderOptionInfo>{
                "display_name": "Sub domain",
                "short_desc": "Zoho subdomain",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Zoho subdomain for your account (zoho or zohocloud)",
                "default_value": ZohoInventoryRestClient::ZohoInventoryRestClientIo::DefaultSubdomain,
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
                "default_value": ZohoInventoryRestClient::ZohoInventoryRestClientIo::DefaultDomain,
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
        ZohoInventoryRestClient::ZohoInventoryRestClientIo rest;

        #! Lock protecting @ref rest
        transient Mutex rest_lock();

        #! Cycle-scoped snapshot of @ref rest during a poll (owned by the polling thread)
        *ZohoInventoryRestClient::ZohoInventoryRestClientIo active_poll_rest;

        #! The connection object, if applicable
        *ZohoInventoryRestClient::ZohoInventoryRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(ZohoInventoryRestClient::ZohoInventoryRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(ZohoInventoryRestClient::ZohoInventoryRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.zohoinventoryrestclient) {
            rest = copts.zohoinventoryrestclient;
        } else {
            hash<auto> client_opts = copts.zohoinventoryrestclient_options ?? {};
            if (copts.subdomain) {
                client_opts.subdomain = copts.subdomain;
            }
            if (copts.domain) {
                client_opts.domain = copts.domain;
            }
            rest = new ZohoInventoryRestClient::ZohoInventoryRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    ZohoInventoryRestClient::ZohoInventoryRestClientIo getRestClient() {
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
    *ZohoInventoryRestClient::ZohoInventoryRestConnection getConnection() {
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
        *ZohoInventoryRestClient::ZohoInventoryRestClientIo cur_rest = rest;
        *ZohoInventoryRestClient::ZohoInventoryRestClientIo cur_poll_rest = active_poll_rest;
        rest_lock.unlock();
        locked = False;
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger,
            cur_poll_rest && cur_poll_rest != cur_rest ? (cur_rest, cur_poll_rest) : (cur_rest,));
    }

    #! Returns the options of the form of an action that creates or updates a record
    /** The form has the fields of the type of the request, so the request takes each option of the form

        @param fields the definitions of the fields of the request without the organization
        @param number_texts the names of texts for which the form takes a number, too

        @return the organization and an option for each field; a date and an ID are texts in the form

        @since ZohoInventoryDataProvider 1.6
    */
    static hash<string, hash<ActionOptionInfo>> getActionOptions(hash<auto> fields, *list<string> number_texts) {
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
                string type = inlist(i.key, number_texts ?? ()) ? "softstring" : "string";
                option.type = AbstractDataProviderTypeMap{(option.type.isOrNothingType() ? "*" : "") + type};
            }
            rv{i.key} = option;
        }
        return rv;
    }

    #! Removes the organization_id from a request hash and returns it
    /** Used by all DPAT_API providers to handle organization_id from action options; the organization ID must be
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

        @throw ZOHOINVENTORY-ERROR neither the request nor the REST client has an organization ID

        @since ZohoInventoryDataProvider 1.4
    */
    private string getRequiredOrganizationId(*softstring org_id) {
        string rv = trim(org_id ?? "");
        if (!rv) {
            rv = trim(getActiveRestClient().getOrganizationId() ?? "");
        }
        if (!hasIdText(rv)) {
            throw "ZOHOINVENTORY-ERROR", "organization_id is required: choose an organization";
        }
        return rv;
    }

    #! Returns the record of an answer
    /** The API answers with the record, or with a list that has the record as its only element

        @param response the answer
        @param name the name of the record in the answer; the API writes the name of a shipment order with and without
        an underscore

        @return the record, or @ref nothing if the answer has none

        @since ZohoInventoryDataProvider 1.6
    */
    private static auto getAnsweredRecord(hash<auto> response, string name) {
        auto record = response{name} ?? response{replace(name, "_", "")};
        return record.typeCode() == NT_LIST ? record[0] : record;
    }

    #! Returns the item group of an answer
    /** The documentation of the API has the fields of the group beside the code and the message of the answer, and not
        under a name of their own as for the other records; both forms are taken

        @param response the answer

        @return the item group, or @ref nothing if the answer has none

        @since ZohoInventoryDataProvider 1.6
    */
    private static auto getAnsweredItemGroup(hash<auto> response) {
        return response.item_group
            ?? (response.group_id.val() ? response - ("code", "message") : NOTHING);
    }

    #! Returns the ID of a record, URL-encoded
    /** @param name the name of the option with the ID, for the text of the exception
        @param id the ID, if any
        @param operation the name of the operation, for the text of the exception

        @return the ID without leading and trailing whitespace, URL-encoded

        @throw ZOHOINVENTORY-ERROR there is no ID, or it has neither a letter nor a digit

        @since ZohoInventoryDataProvider 1.4
    */
    private static string getPathId(string name, *softstring id, string operation) {
        string rv = trim(id ?? "");
        if (!ZohoInventoryDataProviderBase::hasIdText(rv)) {
            throw "ZOHOINVENTORY-ERROR", sprintf("%s is required for %s operation; an ID has letters or digits", name,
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

    #! Makes a GET request to the Zoho Inventory API
    /** @param path the API path
        @param params optional query parameters
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params, *string org_id) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", addOrganizationId(url, org_id));
    }

    #! Makes a POST request to the Zoho Inventory API
    /** @param path the API path
        @param body the request body
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body, *string org_id) {
        return doRestRequest("POST", addOrganizationId(path, org_id), body);
    }

    #! Makes a PUT request to the Zoho Inventory API
    /** @param path the API path
        @param body the request body
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body, *string org_id) {
        return doRestRequest("PUT", addOrganizationId(path, org_id), body);
    }

    #! Makes a DELETE request to the Zoho Inventory API
    /** @param path the API path
        @param org_id the organization ID for this request only; if not set, the client's organization ID is used
        @return the response body

        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path, *string org_id) {
        return doRestRequest("DELETE", addOrganizationId(path, org_id));
    }

    #! Makes a REST request with retry and rate limit handling
    /** @param method the HTTP method
        @param path the API path
        @param body optional request body
        @return the response body

        @throw ZOHOINVENTORY-ERROR if an unsupported HTTP method is requested
        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        int retries = 0;
        while (True) {
            try {
                *bool send_body = RequestMethods{method};
                if (!exists send_body) {
                    throw "ZOHOINVENTORY-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                hash<auto> response = getActiveRestClient().restDoRequest(method, path, send_body ? body : NOTHING);

                # Check for rate limiting (response header names are lowercase); there is no wait while a data
                # provider requests example data in this thread (see DataProviderRetryUtil::runWithoutRetries())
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

    #! Checks the Zoho Inventory API response for errors
    /** @param response the API response hash

        @throw ZOHOINVENTORY-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Zoho Inventory API returns code and message in the body
        if (response.body.code.val() && response.body.code != 0) {
            string err_msg = response.body.message ?? "Unknown Zoho Inventory API error";
            throw "ZOHOINVENTORY-API-ERROR", err_msg, response.body;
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
        foreach string key in (keys copts.zohoinventoryrestclient_options) {
            rv{key} = copts.zohoinventoryrestclient_options{key};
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
            "vendors": True,
            "contact_persons": True,
            "items": True,
            "item_groups": True,
            "salesorders": True,
            "purchaseorders": True,
            "packages": True,
            "invoices": True,
            "shipmentorders": True,
            "inventory_adjustments": True,
            "currencies": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        # Extract organization_id from action_opts if provided
        *string org_id = action_opts.organization_id;

        switch (type) {
            case "organizations": return getReferenceOrganizations();
            case "contacts": return getReferenceContacts(NOTHING, org_id);
            case "customers": return getReferenceContacts("customer", org_id);
            case "vendors": return getReferenceContacts("vendor", org_id);
            case "contact_persons": return getReferenceContactPersons(org_id);
            case "items": return getReferenceItems(org_id);
            case "item_groups": return getReferenceItemGroups(org_id);
            case "salesorders": return getReferenceSalesOrders(org_id);
            case "purchaseorders": return getReferencePurchaseOrders(org_id);
            case "packages": return getReferencePackages(org_id);
            case "invoices": return getReferenceInvoices(org_id);
            case "shipmentorders": return getReferenceShipmentOrders(org_id);
            case "inventory_adjustments": return getReferenceInventoryAdjustments(org_id);
            case "currencies": return getReferenceCurrencies(org_id);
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
    /** @param contact_type optional contact type filter ("customer" or "vendor")
        @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceContacts(*string contact_type, *string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            if (contact_type) {
                params.contact_type = contact_type;
            }
            hash<auto> response = doGet("/contacts", params);
            if (response.contacts) {
                foreach hash<auto> contact in (response.contacts) {
                    string display_name = contact.contact_name ?? sprintf("Contact %s", contact.contact_id);
                    string type_label;
                    switch (contact.contact_type) {
                        case "customer": type_label = "Customer"; break;
                        case "vendor": type_label = "Vendor"; break;
                        default: type_label = "Contact"; break;
                    }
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
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceItems(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/items", params);
            if (response.items) {
                foreach hash<auto> item in (response.items) {
                    string display_name = item.name ?? sprintf("Item %s", item.item_id);
                    if (item.sku.val()) {
                        display_name += sprintf(" (%s)", item.sku);
                    }
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": item.sku ?? "",
                        "desc": sprintf("%s (SKU: %s, ID: %s)", item.name ?? "Item", item.sku ?? "N/A",
                            item.item_id),
                        "value": item.item_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available item groups for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceItemGroups(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/itemgroups", params);
            if (response.itemgroups) {
                foreach hash<auto> group in (response.itemgroups) {
                    string display_name = group.group_name ?? sprintf("Item group %s", group.group_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": group.group_id,
                        "desc": sprintf("%s (ID: %s)", display_name, group.group_id),
                        "value": group.group_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available sales orders for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceSalesOrders(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/salesorders", params);
            if (response.salesorders) {
                foreach hash<auto> order in (response.salesorders) {
                    string display_name = order.salesorder_number
                        ?? sprintf("Sales order %s", order.salesorder_id);
                    string customer = order.customer_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, customer, order.salesorder_id),
                        "value": order.salesorder_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available purchase orders for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferencePurchaseOrders(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/purchaseorders", params);
            if (response.purchaseorders) {
                foreach hash<auto> order in (response.purchaseorders) {
                    string display_name = order.purchaseorder_number
                        ?? sprintf("Purchase order %s", order.purchaseorder_id);
                    string vendor = order.vendor_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": vendor,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, vendor, order.purchaseorder_id),
                        "value": order.purchaseorder_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available packages for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferencePackages(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/packages", params);
            if (response.packages) {
                foreach hash<auto> pkg in (response.packages) {
                    string display_name = pkg.package_number ?? sprintf("Package %s", pkg.package_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": pkg.package_id,
                        "desc": sprintf("%s (ID: %s)", display_name, pkg.package_id),
                        "value": pkg.package_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available invoices for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceInvoices(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/invoices", params);
            if (response.invoices) {
                foreach hash<auto> invoice in (response.invoices) {
                    string display_name = invoice.invoice_number
                        ?? sprintf("Invoice %s", invoice.invoice_id);
                    string customer = invoice.customer_name ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": customer,
                        "desc": sprintf("%s - %s (ID: %s)", display_name, customer, invoice.invoice_id),
                        "value": invoice.invoice_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available shipment orders for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceShipmentOrders(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/shipmentorders", params);
            if (response.shipment_orders) {
                foreach hash<auto> shipment in (response.shipment_orders) {
                    string display_name = shipment.shipment_number
                        ?? sprintf("Shipment %s", shipment.shipment_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": shipment.shipment_id,
                        "desc": sprintf("%s (ID: %s)", display_name, shipment.shipment_id),
                        "value": shipment.shipment_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available inventory adjustments for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceInventoryAdjustments(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/inventoryadjustments", params);
            if (response.inventory_adjustments) {
                foreach hash<auto> adj in (response.inventory_adjustments) {
                    string display_name = adj.reference_number
                        ?? sprintf("Adjustment %s", adj.inventory_adjustment_id);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": adj.inventory_adjustment_id,
                        "desc": sprintf("%s (ID: %s)", display_name, adj.inventory_adjustment_id),
                        "value": adj.inventory_adjustment_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available contact persons for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceContactPersons(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            # Get contacts first, then collect contact persons from each
            hash<auto> response = doGet("/contacts", params);
            if (response.contacts) {
                foreach hash<auto> contact in (response.contacts) {
                    try {
                        hash<auto> cp_response = doGet(
                            sprintf("/contacts/%s/contactpersons", contact.contact_id), params);
                        if (cp_response.contact_persons) {
                            foreach hash<auto> cp in (cp_response.contact_persons) {
                                string cp_name = "";
                                if (cp.first_name.val()) {
                                    cp_name = cp.first_name;
                                }
                                if (cp.last_name.val()) {
                                    cp_name += (cp_name.val() ? " " : "") + cp.last_name;
                                }
                                if (!cp_name.val()) {
                                    cp_name = cp.email ?? sprintf("Contact person %s",
                                        cp.contact_person_id);
                                }
                                string contact_name = contact.contact_name ?? "Unknown Contact";
                                rv += <AllowedValueInfo>{
                                    "display_name": cp_name,
                                    "short_desc": contact_name,
                                    "desc": sprintf("%s (%s, ID: %s)", cp_name, contact_name,
                                        cp.contact_person_id),
                                    "value": cp.contact_person_id,
                                };
                            }
                        }
                    } catch () {
                        # Skip contacts where we can't fetch contact persons
                    }
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }

    #! Returns available currencies for reference data
    /** @param org_id optional organization ID from action options
    */
    private *list<hash<AllowedValueInfo>> getReferenceCurrencies(*string org_id) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (org_id) {
                params.organization_id = org_id;
            }
            hash<auto> response = doGet("/settings/currencies", params);
            if (response.currencies) {
                foreach hash<auto> currency in (response.currencies) {
                    string display_name = currency.currency_name
                        ?? sprintf("Currency %s", currency.currency_id);
                    string code = currency.currency_code ?? "";
                    rv += <AllowedValueInfo>{
                        "display_name": code.val() ? sprintf("%s (%s)", display_name, code) : display_name,
                        "short_desc": code,
                        "desc": sprintf("%s - %s (ID: %s)", code, display_name, currency.currency_id),
                        "value": currency.currency_id,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # Silently ignore errors when fetching reference data
        }
        return rv;
    }


    #! Returns the cycle-scoped REST client snapshot when polling, or snapshots @ref rest under @ref rest_lock
    private ZohoInventoryRestClient::ZohoInventoryRestClientIo getActiveRestClient() {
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
        if (!(connobj instanceof ZohoInventoryRestClient::ZohoInventoryRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a "
                "\"ZohoInventoryRestClient::ZohoInventoryRestClientIo\" object; got %y instead",
                self.className(), connobj.className());
        }
        ZohoInventoryRestClient::ZohoInventoryRestClientIo r =
            cast<ZohoInventoryRestClient::ZohoInventoryRestClientIo>(connobj);
        {
            AutoLock al(rest_lock);
            rest = r;
            if (conn instanceof ZohoInventoryRestClient::ZohoInventoryRestConnection) {
                self.conn = cast<ZohoInventoryRestClient::ZohoInventoryRestConnection>(conn);
            } else {
                remove self.conn;
            }
        }
        # once it is stored, where setLogger() reaches it; it gets the provider's logger if the calling code may give it
        syncLazyClientLogger(r, NOTHING, True);
    }

    #! Updates a renewed token in place on the running REST client
    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        *ZohoInventoryRestClient::ZohoInventoryRestClientIo r = getRestClient();
        if (!r) {
            return False;
        }
        return r.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True);
    }
}

} # namespace ZohoInventoryDataProvider
