# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InsightlyDataProvider module definition

/*  InsightlyDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InsightlyDataProvider module
public namespace InsightlyDataProvider {

#! Base class for Insightly data providers
public class InsightlyDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Insightly data providers
        const BaseConstructorOptions = {
            "insightlyrestclient": <DataProviderOptionInfo>{
                "display_name": "Insightly REST client",
                "short_desc": "The InsightlyRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo")),
                "desc": "The RestClientIo object to use for API calls",
            },
            "insightlyrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Insightly REST client options",
                "short_desc": "Options for creating an InsightlyRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating an InsightlyRestClientIo object if one is not "
                    "provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };

        #! Common search options for all list/find collection providers
        /** Pagination, brief/count_total, and Search-endpoint filters
            (<tt>updated_after_utc</tt>, <tt>field_name</tt>, <tt>field_value</tt>).
            Resource-specific id options are added per-collection.
        */
        const CommonSearchOptions = {
            "skip": <DataProviderOptionInfo>{
                "display_name": "Skip",
                "short_desc": "Number of records to skip",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Number of records to skip for pagination",
                "preselected": True,
            },
            "top": <DataProviderOptionInfo>{
                "display_name": "Top",
                "short_desc": "Maximum number of records to return",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of records to return (max " + MaxPageSize + ")",
                "preselected": True,
            },
            "brief": <DataProviderOptionInfo>{
                "display_name": "Brief",
                "short_desc": "Return brief results",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "If `True`, returns only a subset of fields for each record",
            },
            "count_total": <DataProviderOptionInfo>{
                "display_name": "Count total",
                "short_desc": "Include total count in response",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "If `True`, includes the total count of matching records in the "
                    "`X-Total-Count` response header",
            },
            "updated_after_utc": <DataProviderOptionInfo>{
                "display_name": "Updated after",
                "short_desc": "Only return records updated after this timestamp",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Only return records that were updated after the given timestamp. "
                    "Routes the request through Insightly's `/Search` endpoint. "
                    "Format: ISO 8601, e.g. `2026-04-09T16:58:14Z`. A time without a time zone is in "
                    "the server's time zone",
            },
            "field_name": <DataProviderOptionInfo>{
                "display_name": "Field name",
                "short_desc": "Filter by a standard or custom field name",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Standard field name (e.g. `LEAD_RATING`) or custom field name "
                    "(e.g. `MyCustomField__c`) to filter on. Must be paired with `field_value`. "
                    "Routes the request through Insightly's `/Search` endpoint.",
            },
            "field_value": <DataProviderOptionInfo>{
                "display_name": "Field value",
                "short_desc": "Value to match for the named field",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Value to match against `field_name`. Must be paired with `field_name`. "
                    "Routes the request through Insightly's `/Search` endpoint.",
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
        *InsightlyRestClient::InsightlyRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(InsightlyRestClient::InsightlyRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync(True);
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.insightlyrestclient) {
            rest = copts.insightlyrestclient;
        } else {
            hash<auto> client_opts = copts.insightlyrestclient_options ?? {};
            rest = new InsightlyRestClient::InsightlyRestClientIo(client_opts);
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
    *InsightlyRestClient::InsightlyRestConnection getConnection() {
        AutoLock al(rest_lock);
        return conn;
    }

    #! Makes a GET request to the Insightly API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a GET request to the Insightly API and returns a list
    /** Insightly returns flat JSON arrays for list endpoints
    */
    list<auto> doGetList(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequestList("GET", url);
    }

    #! Makes a POST request to the Insightly API
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Insightly API
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Insightly API
    /** @param path the API path
        @return the response body if it is a hash, or an empty hash otherwise
    */
    hash<auto> doDelete(string path) {
        return doRestRequest("DELETE", path);
    }

    #! Fetches all pages from a GET endpoint using OData skip/top pagination
    /** @param path the API path
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @return a list of all result records

        Insightly returns flat JSON arrays; pagination is done via \c skip and \c top query params.

        @throw PAGINATION-LIMIT-ERROR the list does not end
    */
    list<hash<auto>> fetchAllPages(string path, *hash<auto> params, *int limit) {
        int page_count = 0;
        return fetchPages(path, params, limit, \page_count);
    }

    #! Fetches all pages and counts the requests
    /** @param path the API path
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @param page_count the number of the page that is requested; if an error is raised, the page that failed
        @return a list of all result records
    */
    private list<hash<auto>> fetchPages(string path, *hash<auto> params, *int limit, reference<int> page_count) {
        if (exists limit && limit <= 0) {
            return ();
        }
        list<hash<auto>> results = ();
        int skip = 0;
        int top = limit && limit < DefaultPageSize ? limit : DefaultPageSize;
        hash<string, bool> seen_pages = {};

        while (True) {
            AbstractDataProvider::checkPaginationProgress(\seen_pages, string(skip), ++page_count);
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> qparams = params ?? {};
            qparams.skip = skip;
            qparams.top = top;

            list<auto> page = doGetList(path, qparams);
            if (page) {
                results += page;
            }
            if (limit && results.size() >= limit) {
                results = results[0..limit-1];
                break;
            }
            # If we got fewer records than requested, we've reached the end
            if (!page || page.size() < top) {
                break;
            }
            skip += top;
        }
        return results;
    }

    #! Makes a REST request with retry and rate limit handling (returns hash)
    private hash<auto> doRestRequest(string method, string path, auto body = NOTHING) {
        auto result = doRestRequestIntern(method, path, body);
        return result.typeCode() == NT_HASH ? result : {};
    }

    #! Makes a REST request with retry and rate limit handling (returns list)
    private list<auto> doRestRequestList(string method, string path, auto body = NOTHING) {
        auto result = doRestRequestIntern(method, path, body);
        return result.typeCode() == NT_LIST ? result : ();
    }

    #! Internal REST request implementation
    private auto doRestRequestIntern(string method, string path, auto body = NOTHING) {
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
                        throw "INSIGHTLY-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                return InsightlyDataProviderBase::markUtcDates(response.body);
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the Insightly API error message if available
    /** Insightly returns error bodies in several inconsistent shapes depending on the endpoint and
        error class (all observed live):
        - List with uppercase keys: <tt>[{&quot;FIELD_NAME&quot;:</tt> "...", "MESSAGE": "..."}]  (validation)
        - List with TitleCase keys: <tt>[{&quot;Name&quot;:</tt> "...", "Message": "..."}]  (malformed JSON)
        - Plain text string: \c "Field 'ownerUserId' must contain a valid id"
        - Plain number (echoed ID) or empty body

        The helper normalises all the JSON-ish shapes and ignores anything that's not meaningful.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        auto body = arg.body;
        switch (body.typeCode()) {
            case NT_LIST: {
                if (!body) {
                    return desc;
                }
                list<string> parts = ();
                foreach auto e in (body) {
                    if (e.typeCode() != NT_HASH) {
                        push parts, sprintf("%y", e);
                        continue;
                    }
                    *string field = DataProvider::DataProviderErrorUtil::firstStringAt(
                        e, ("FIELD_NAME", "field_name", "Field", "field", "Name"));
                    *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(
                        e, ("MESSAGE", "Message", "message", "msg"));
                    string part = field ?? "";
                    if (msg.val()) {
                        part = part.val() ? part + ": " + msg : msg;
                    }
                    if (part.val()) {
                        push parts, part;
                    }
                }
                if (parts) {
                    desc += ": " + (parts.size() == 1 ? parts[0] : "[" + join("; ", parts) + "]");
                }
                return desc;
            }
            case NT_STRING:
                if (body.val()) {
                    desc += ": " + body;
                }
                return desc;
            case NT_HASH: {
                *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(
                    body, ("message", "Message", "MESSAGE", "error", "Error", "ERROR"));
                if (msg.val()) {
                    desc += ": " + msg;
                }
                return desc;
            }
        }
        return desc;
    }

    #! Checks if a request should be retried
    private bool retryRequest(string method, hash<ExceptionInfo> ex, reference<int> retries) {
        if (!RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        if (retries >= MaxRetries || DataProviderRetryUtil::retriesSuppressed()) {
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

    #! Formats a date value as an ISO 8601 UTC string for use with Insightly's <tt>updated_after_utc</tt>
    /** @param d the date value, which is converted to UTC
        @return a string in the form \c "YYYY-MM-DDTHH:mm:SSZ"
    */
    static string formatUtcIso8601(date d) {
        return gmtime(d).format("YYYY-MM-DDTHH:mm:SS") + "Z";
    }

    #! Returns the body of an answer with the time zone in its UTC dates
    /** Insightly documents a form without a time zone for the dates in the data of a record
        (<tt>2026-07-01 08:30:00</tt>), and such a text is read as a date of the server's time zone.  So a date and time
        without a time zone in a field whose name ends in \c _UTC is returned with it
        (<tt>2026-07-01T08:30:00Z</tt>).  The date and the time can also have a \c "T" between them, and the seconds a
        fraction.  A text in any other form and all other fields are not changed

        @param body the body of an answer: a record or a list of records

        @return the body with the time zone in its UTC dates
    */
    static auto markUtcDates(auto body) {
        switch (body.typeCode()) {
            case NT_LIST:
                return map InsightlyDataProviderBase::markUtcDates($1), body;
            case NT_HASH:
                return body + (map {$1: replace(body{$1}, " ", "T") + "Z"}, keys body,
                    $1 =~ /_UTC$/ && body{$1}.typeCode() == NT_STRING
                    && body{$1} =~ /^[0-9]{4}-[0-9]{2}-[0-9]{2}[ T][0-9]{2}:[0-9]{2}:[0-9]{2}(\.[0-9]+)?$/);
        }
        return body;
    }

    #! Returns the body of a request with its UTC dates in the form that Insightly documents
    /** Insightly documents the form \c "yyyy-MM-dd HH:mm:ss" for the dates in the data of a record, without a word on a
        time zone.  Each date in a field whose name ends in \c _UTC is sent in this form, in UTC and without fractions
        of a second; the other fields are not changed

        @param body the body of a request that creates or updates a record

        @return the body with its UTC dates as strings
    */
    static hash<auto> serializeUtcDates(hash<auto> body) {
        return body + (map {$1: gmtime(body{$1}).format("YYYY-MM-DD HH:mm:SS")}, keys body,
            $1 =~ /_UTC$/ && body{$1}.typeCode() == NT_DATE);
    }

    #! Builds list/search query parameters from a SearchOptions hash
    /** Translates SearchOptions keys to Insightly's expected query string parameters.
        Booleans are stringified to \c "true"/\c "false"; \c updated_after_utc is formatted
        as ISO 8601.
    */
    static hash<auto> buildListParams(*hash<auto> search_options) {
        hash<auto> params = {};
        if (search_options.skip) {
            params.skip = search_options.skip;
        }
        if (search_options.top) {
            params.top = search_options.top;
        }
        if (exists search_options.brief) {
            params.brief = search_options.brief ? "true" : "false";
        }
        if (exists search_options.count_total) {
            params.count_total = search_options.count_total ? "true" : "false";
        }
        if (search_options.field_name.val()) {
            params.field_name = search_options.field_name;
        }
        if (exists search_options.field_value && string(search_options.field_value).val()) {
            params.field_value = search_options.field_value;
        }
        if (search_options.updated_after_utc) {
            params.updated_after_utc = InsightlyDataProviderBase::formatUtcIso8601(
                search_options.updated_after_utc);
        }
        return params;
    }

    #! Returns whether the search options require routing through Insightly's <tt>/Search</tt> endpoint
    /** The <tt>/Search</tt> endpoint is required for any of \c field_name, \c field_value, or
        \c updated_after_utc filters; the plain list endpoint only supports pagination and
        \c brief / \c count_total.
    */
    static bool requiresSearchEndpoint(*hash<auto> search_options) {
        return exists search_options.field_name
            || exists search_options.field_value
            || exists search_options.updated_after_utc;
    }

    #! Runs a list/search request and returns a record iterator
    /** Centralises the id-fetch, pagination, and <tt>/Search</tt>-endpoint routing logic so each
        collection provider's \c searchRecordsImpl() boils down to a single call.

        @param resource the API resource path (e.g. \c "Contacts")
        @param where_cond the where condition (passed through to the iterator)
        @param search_options the SearchOptions hash from the caller; the resource-specific
        id field name is read via \a id_field
        @param id_field the SearchOptions key holding the resource id (defaults to \c "id")
        @return a record iterator over the matching records
    */
    private AbstractDataProviderRecordIterator<hash<auto>> runListSearch(string resource,
            *hash<auto> where_cond, *hash<auto> search_options, string id_field = "id") {
        if (search_options{id_field}) {
            hash<auto> result = doGet(resource + "/" + string(search_options{id_field}));
            list<hash<auto>> records = result ? (result,) : ();
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records),
                where_cond, search_options);
        }
        if (exists search_options.top && search_options.top <= 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()),
                where_cond, search_options);
        }
        bool use_search = InsightlyDataProviderBase::requiresSearchEndpoint(search_options);
        string path = use_search ? resource + "/Search" : resource;
        hash<auto> params = InsightlyDataProviderBase::buildListParams(search_options);
        list<hash<auto>> records;
        if (search_options.top || search_options.skip) {
            records = doGetList(path, params);
        } else {
            records = fetchAllPages(path, params);
        }
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records),
            where_cond, search_options);
    }

    #! Fetches records updated after the given timestamp via the <tt>/Search</tt> endpoint
    /** Used by polling watch providers; returns all of the records in Insightly's default
        ordering. Reads the plain list endpoint instead if Insightly refuses the search, which it does with HTTP 400
        or 404 for the first page; any other error is raised.

        @param resource the resource path
        @param since the date and time from which changed records are listed
        @param limit the maximum number of records to return
    */
    list<hash<auto>> fetchRecordsUpdatedAfter(string resource, date since, *int limit) {
        int page_count = 0;
        try {
            return fetchPages(resource + "/Search", {
                "updated_after_utc": InsightlyDataProviderBase::formatUtcIso8601(since),
            }, limit, \page_count);
        } catch (hash<ExceptionInfo> ex) {
            *int status_code = get_exception_arg_hash(ex.arg).status_code;
            if (page_count > 1 || (status_code != 400 && status_code != 404)) {
                rethrow;
            }
            log(LoggerLevel::WARN,
                "Failed to fetch %s/Search?updated_after_utc=%s: %s -- "
                "falling back to plain list",
                resource, InsightlyDataProviderBase::formatUtcIso8601(since),
                log_get_masked_exception_summary(ex));
            return fetchAllPages(resource, NOTHING, limit);
        }
    }

    #! Returns supported reference data types
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "users": True,
            "contacts": True,
            "organisations": True,
            "leads": True,
            "opportunities": True,
            "projects": True,
            "tasks": True,
            "notes": True,
            "calendar_events": True,
            "products": True,
            "emails": True,
            "pipelines": True,
            "pipeline_stages": True,
            "lead_sources": True,
            "lead_statuses": True,
            "opportunity_categories": True,
            "opportunity_state_reasons": True,
            "task_categories": True,
            "project_categories": True,
            "teams": True,
            "note_parent": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type,
            *hash<auto> action_opts) {
        switch (type) {
            case "users": return getReferenceUsers();
            case "contacts": return getReferenceContacts();
            case "organisations": return getReferenceOrganisations();
            case "leads": return getReferenceSimple("Leads", "LEAD_ID", "LAST_NAME");
            case "opportunities": return getReferenceSimple("Opportunities", "OPPORTUNITY_ID",
                "OPPORTUNITY_NAME");
            case "projects": return getReferenceSimple("Projects", "PROJECT_ID",
                "PROJECT_NAME");
            case "tasks": return getReferenceSimple("Tasks", "TASK_ID", "TITLE");
            case "notes": return getReferenceSimple("Notes", "NOTE_ID", "TITLE");
            case "calendar_events": return getReferenceSimple("Events", "EVENT_ID", "TITLE");
            case "products": return getReferenceSimple("Products", "PRODUCT_ID",
                "PRODUCT_NAME");
            case "emails": return getReferenceSimple("Emails", "EMAIL_ID", "SUBJECT");
            case "pipelines": return getReferenceSimple("Pipelines", "PIPELINE_ID",
                "PIPELINE_NAME");
            case "pipeline_stages": return getReferenceSimple("PipelineStages", "STAGE_ID",
                "STAGE_NAME");
            case "lead_sources": return getReferenceSimple("LeadSources", "LEAD_SOURCE_ID",
                "LEAD_SOURCE");
            case "lead_statuses": return getReferenceSimple("LeadStatuses", "LEAD_STATUS_ID",
                "LEAD_STATUS");
            case "opportunity_categories": return getReferenceSimple("OpportunityCategories",
                "CATEGORY_ID", "CATEGORY_NAME");
            case "opportunity_state_reasons": return getReferenceSimple("OpportunityStateReasons",
                "STATE_REASON_ID", "STATE_REASON");
            case "task_categories": return getReferenceSimple("TaskCategories", "CATEGORY_ID",
                "CATEGORY_NAME");
            case "project_categories": return getReferenceSimple("ProjectCategories",
                "CATEGORY_ID", "CATEGORY_NAME");
            case "teams": return getReferenceSimple("Teams", "TEAM_ID", "TEAM_NAME");
            case "note_parent": return getReferenceNoteParent(action_opts);
        }
    }

    #! Returns parent records of the kind selected by <tt>PARENT_TYPE</tt> (cascading reference data)
    /** @param action_opts optional action values. Supported \c PARENT_TYPE values are
        \c Contact, \c Lead, \c Opportunity, \c Organisation, \c Project

        @return the available parents, an empty list for a missing or empty \c PARENT_TYPE,
        or @ref nothing for an unsupported type
    */
    private *list<hash<AllowedValueInfo>> getReferenceNoteParent(*hash<auto> action_opts) {
        *string parent_type = action_opts.PARENT_TYPE;
        if (!parent_type) {
            return ();
        }
        switch (parent_type) {
            case "Contact": return getReferenceContacts();
            case "Organisation": return getReferenceOrganisations();
            case "Lead": return getReferenceSimple("Leads", "LEAD_ID", "LAST_NAME");
            case "Opportunity": return getReferenceSimple("Opportunities", "OPPORTUNITY_ID",
                "OPPORTUNITY_NAME");
            case "Project": return getReferenceSimple("Projects", "PROJECT_ID",
                "PROJECT_NAME");
        }
    }

    #! Returns available users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<auto> users = doGetList("Users");
            foreach hash<auto> user in (users) {
                string display = sprintf("%s %s", user.FIRST_NAME ?? "", user.LAST_NAME ?? "");
                display = trim(display);
                if (!display) {
                    display = sprintf("User %d", user.USER_ID);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": user.EMAIL_ADDRESS ?? "",
                    "value": int(user.USER_ID),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch users reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available contacts for reference data
    private *list<hash<AllowedValueInfo>> getReferenceContacts() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<auto> contacts = doGetList("Contacts?top=100");
            foreach hash<auto> contact in (contacts) {
                string display = sprintf("%s %s", contact.FIRST_NAME ?? "",
                    contact.LAST_NAME ?? "");
                display = trim(display);
                if (!display) {
                    display = sprintf("Contact %d", contact.CONTACT_ID);
                }
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": contact.EMAIL_ADDRESS ?? "",
                    "value": int(contact.CONTACT_ID),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch contacts reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available organisations for reference data
    private *list<hash<AllowedValueInfo>> getReferenceOrganisations() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<auto> orgs = doGetList("Organisations?top=100");
            foreach hash<auto> org in (orgs) {
                rv += <AllowedValueInfo>{
                    "display_name": org.ORGANISATION_NAME
                        ?? sprintf("Organisation %d", org.ORGANISATION_ID),
                    "value": int(org.ORGANISATION_ID),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch organisations reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns reference data from a simple list endpoint
    /** @param endpoint the API endpoint (e.g., \c "Pipelines")
        @param id_field the field name for the ID value
        @param label_field the field name for the display label
        @return a list of allowed values from the endpoint
    */
    private *list<hash<AllowedValueInfo>> getReferenceSimple(string endpoint, string id_field,
            string label_field) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<auto> items = doGetList(endpoint);
            foreach hash<auto> item in (items) {
                rv += <AllowedValueInfo>{
                    "display_name": item{label_field}
                        ?? sprintf("ID %d", item{id_field}),
                    "value": int(item{id_field}),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch %s reference data: %s",
                endpoint, log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Converts create request fields to optional fields for update request types
    /** Sets <tt>required</tt> to <tt>False</tt> on every field. Only string, int, float, bool, date
        and their soft variants are converted to their or-nothing types.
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
            if (conn instanceof InsightlyRestClient::InsightlyRestConnection) {
                self.conn = cast<InsightlyRestClient::InsightlyRestConnection>(conn);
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

} # namespace InsightlyDataProvider
