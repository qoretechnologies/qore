# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore CircleDataProvider module definition

/*  CircleDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the CircleDataProvider module
public namespace CircleDataProvider {

#! Base class for Circle data providers
public class CircleDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Circle data providers
        const BaseConstructorOptions = {
            "circlerestclient": <DataProviderOptionInfo>{
                "display_name": "Circle REST client",
                "short_desc": "The CircleRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo")),
                "desc": "The RestClientIo object to use for API calls",
            },
            "circlerestclient_options": <DataProviderOptionInfo>{
                "display_name": "Circle REST client options",
                "short_desc": "Options for creating a CircleRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a CircleRestClientIo object if one is not provided "
                    "directly",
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
        *CircleRestClient::CircleRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(CircleRestClient::CircleRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync(True);
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.circlerestclient) {
            rest = copts.circlerestclient;
        } else {
            hash<auto> client_opts = copts.circlerestclient_options ?? {};
            rest = new CircleRestClient::CircleRestClientIo(client_opts);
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
    *CircleRestClient::CircleRestConnection getConnection() {
        AutoLock al(rest_lock);
        return conn;
    }

    #! Makes a GET request to the Circle API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Circle API
    hash<auto> doPost(string path, *hash<auto> body) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Circle API
    hash<auto> doPut(string path, *hash<auto> body) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a PATCH request to the Circle API
    hash<auto> doPatch(string path, *hash<auto> body) {
        return doRestRequest("PATCH", path, body);
    }

    #! Makes a DELETE request to the Circle API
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
        int page_size = limit && limit < DefaultPageSize ? limit : DefaultPageSize;
        int page = 1;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            # "auto!": a caller's literal params may be narrowed, e.g. to hash<string, string> for {"q": "x"},
            # and adding the int "page" key would then raise RUNTIME-TYPE-ERROR
            hash<auto!> qparams = params ?? {};
            qparams.page = page;
            qparams.per_page = page_size;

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
            # Check for next page
            if (!response.has_next_page) {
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
                    case "PATCH":
                        response = getActiveRestClient().restPatch(path, body);
                        break;
                    case "DELETE":
                        response = getActiveRestClient().restDel(path);
                        break;
                    default:
                        throw "CIRCLE-ERROR", sprintf("unsupported HTTP method: %s", method);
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

    #! Returns an enriched error description that includes the Circle API error message if available
    /** Circle errors follow the OpenAPI-defined \c error schema:
        \c {"success": false, "message": "<prose>", "error_details": <string|object|array|null>}.

        \c error_details is polymorphic: often a nested \c {"message": "..."} hash on 404s, an
        ActiveModel-style \c {"field": ["err1", ...]} hash on 422s, a plain string describing the
        concrete validation failure, or empty/\c null.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        *string msg = DataProvider::DataProviderErrorUtil::firstStringAt(arg.body, ("message",));
        if (msg.val()) {
            desc = sprintf("%s: %s", desc, msg);
        }
        if (arg.body.typeCode() == NT_HASH) {
            *string details = formatErrorDetails(arg.body.error_details);
            if (details.val()) {
                desc += sprintf(" (%s)", details);
            }
        }
        return desc;
    }

    #! Renders Circle's polymorphic \c error_details field into a compact string, or \c NOTHING
    private *string formatErrorDetails(auto ed) {
        switch (ed.typeCode()) {
            case NT_STRING:
                return ed.val() ? ed : NOTHING;
            case NT_HASH: {
                if (!ed) {
                    return NOTHING;
                }
                *string nested = DataProvider::DataProviderErrorUtil::firstStringAt(ed, ("message",));
                if (nested.val() && keys ed == ("message",)) {
                    return nested;
                }
                list<string> parts = ();
                foreach string field in (keys ed) {
                    auto v = ed{field};
                    if (v.typeCode() == NT_LIST && v) {
                        list<string> msgs = map $1.typeCode() == NT_STRING ? $1 : sprintf("%y", $1), v;
                        push parts, sprintf("%s: %s", field, join(", ", msgs));
                    } else if (v.typeCode() == NT_STRING && v.val()) {
                        push parts, sprintf("%s: %s", field, v);
                    }
                }
                return parts ? join("; ", parts) : NOTHING;
            }
            case NT_LIST:
                return ed ? sprintf("%y", ed) : NOTHING;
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

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                string sval = string(val);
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

    #! Returns information on supported reference data
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "communities": True,
            "posts": True,
            "spaces": True,
            "members": True,
            "space_groups": True,
            "tags": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type,
            *hash<auto> action_opts) {
        switch (type) {
            case "communities": return getReferenceCommunities();
            case "posts": return getReferencePosts(action_opts);
            case "spaces": return getReferenceSpaces();
            case "members": return getReferenceMembers();
            case "space_groups": return getReferenceSpaceGroups();
            case "tags": return getReferenceTags();
        }
    }

    #! Returns available communities for reference data
    private *list<hash<AllowedValueInfo>> getReferenceCommunities() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> communities = fetchAllPages("communities", "records", NOTHING, 100);
            foreach hash<auto> community in (communities) {
                rv += <AllowedValueInfo>{
                    "display_name": community.name ?? sprintf("Community %d", community.id),
                    "short_desc": string(community.id),
                    "value": int(community.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch communities reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available posts for reference data
    private *list<hash<AllowedValueInfo>> getReferencePosts(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> params;
            if (action_opts.space_id) {
                params.space_id = action_opts.space_id;
            }
            list<hash<auto>> posts = fetchAllPages("posts", "records", params, 100);
            foreach hash<auto> post in (posts) {
                rv += <AllowedValueInfo>{
                    "display_name": post.name ?? sprintf("Post %d", post.id),
                    "short_desc": string(post.id),
                    "value": int(post.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch posts reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available spaces for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSpaces() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> spaces = fetchAllPages("spaces", "records", NOTHING, 100);
            foreach hash<auto> space in (spaces) {
                rv += <AllowedValueInfo>{
                    "display_name": space.name,
                    "short_desc": string(space.id),
                    "value": int(space.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch spaces reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available members for reference data
    private *list<hash<AllowedValueInfo>> getReferenceMembers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> members = fetchAllPages("community_members", "records",
                NOTHING, 100);
            foreach hash<auto> member in (members) {
                string display = member.name ?? member.email ?? sprintf("Member %d", member.id);
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": string(member.id),
                    "value": int(member.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch members reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available member tags for reference data
    private *list<hash<AllowedValueInfo>> getReferenceTags() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> tags = fetchAllPages("member_tags", "records", NOTHING, 100);
            foreach hash<auto> tag in (tags) {
                rv += <AllowedValueInfo>{
                    "display_name": tag.name ?? sprintf("Tag %d", tag.id),
                    "short_desc": string(tag.id),
                    "value": int(tag.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch tags reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available space groups for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSpaceGroups() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> groups = fetchAllPages("space_groups", "records", NOTHING, 100);
            foreach hash<auto> group in (groups) {
                rv += <AllowedValueInfo>{
                    "display_name": group.name,
                    "short_desc": string(group.id),
                    "value": int(group.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch space groups reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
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
            if (conn instanceof CircleRestClient::CircleRestConnection) {
                self.conn = cast<CircleRestClient::CircleRestConnection>(conn);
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

} # namespace CircleDataProvider
