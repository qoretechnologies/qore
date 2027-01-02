# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SmartSheetDataProvider module definition

/*  SmartSheetDataProviderBase.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SmartSheetDataProvider module
public namespace SmartSheetDataProvider {

#! Base class for SmartSheet data providers
public class SmartSheetDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for SmartSheet data providers
        const BaseConstructorOptions = {
            "smartsheetrestclient": <DataProviderOptionInfo>{
                "display_name": "Smartsheet REST client",
                "short_desc": "The SmartSheetRestClientIo object",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo")),
                "desc": "The RestClientIo object to use for API calls",
            },
            "smartsheetrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Smartsheet REST client options",
                "short_desc": "Options for creating a SmartSheetRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a SmartSheetRestClientIo object if one is not "
                    "provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };
    }

    private {
        #! The REST client object for API calls (async RestClientIo)
        RestClientIo::RestClientIo rest;

        #! The connection object, if applicable
        *SmartSheetRestClient::SmartSheetRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client (async)
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(SmartSheetRestClient::SmartSheetRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync(True);
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.smartsheetrestclient) {
            rest = copts.smartsheetrestclient;
        } else {
            hash<auto> client_opts = copts.smartsheetrestclient_options ?? {};
            rest = new SmartSheetRestClient::SmartSheetRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    RestClientIo::RestClientIo getRestClient() {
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
    *SmartSheetRestClient::SmartSheetRestConnection getConnection() {
        return conn;
    }

    public {
        #! Fixed API row fields that must never be overwritten by sheet cell values
        const FixedRowFields = {
            "id": True,
            "rowNumber": True,
            "parentId": True,
            "createdAt": True,
            "modifiedAt": True,
        };
    }

    #! Maps a raw Smartsheet API row to a record while keeping fixed row fields separate from cell values
    static hash<auto> mapApiRowToRecord(hash<auto> row, hash<SmartSheetRecordInfo> record_info) {
        # an untyped hash: cell values can have any type; skip cells whose column title collides with a fixed
        # row field and assign the real API fixed fields afterward so row.id is never overwritten
        hash<auto> rv = {};
        if (row.cells) {
            foreach hash<auto> cell in (row.cells) {
                *string col_name = record_info.column_id_to_name{string(cell.columnId)};
                if (col_name && !FixedRowFields{col_name}) {
                    rv{col_name} = cell.value;
                }
            }
        }
        map rv{$1} = row{$1}, keys FixedRowFields;
        return rv;
    }

    #! Makes a GET request to the Smartsheet API
    hash<auto> doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("GET", url);
    }

    #! Makes a POST request to the Smartsheet API
    hash<auto> doPost(string path, auto body = NOTHING) {
        return doRestRequest("POST", path, body);
    }

    #! Makes a PUT request to the Smartsheet API
    hash<auto> doPut(string path, auto body = NOTHING) {
        return doRestRequest("PUT", path, body);
    }

    #! Makes a DELETE request to the Smartsheet API
    hash<auto> doDelete(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        return doRestRequest("DELETE", url);
    }

    #! Workspace pages can be short or empty even when a continuation token follows
    list<hash<auto>> fetchWorkspaces(*int limit = NOTHING) {
        list<hash<auto>> results = ();
        hash<auto!> params = {"maxItems": DefaultPageSize};
        hash<string, bool> seen = {};
        while (True) {
            hash<auto> response = doGet("workspaces", params);
            results += response.data ?? ();
            if (limit && results.size() >= limit) {
                return results[0..limit-1];
            }
            *string token = response.lastKey;
            if (!token.val()) {
                return results;
            }
            if (seen{token}) {
                throw "SMARTSHEET-ERROR", "Repeated lastKey while listing workspaces";
            }
            seen{token} = True;
            params.lastKey = token;
        }
    }

    #! Fetches all pages from a GET endpoint using page-based pagination
    /** @param path the API path
        @param result_key the key in the response containing the result list
        @param params optional query parameters
        @param limit optional maximum number of results to return
        @return a list of all result records
    */
    list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> params,
            *int limit) {
        list<hash<auto>> results = ();
        int page = 1;
        int page_size = limit && limit < DefaultPageSize ? limit : DefaultPageSize;

        while (True) {
            # hash<auto!>: the given hash may be narrowed (ex: hash<string, string>); adding paging keys would throw
            hash<auto!> qparams = params ?? {};
            qparams.page = page;
            qparams.pageSize = page_size;

            hash<auto> response = doGet(path, qparams);
            if (response{result_key}) {
                results += response{result_key};
            }
            if (limit && results.size() >= limit) {
                results = results[0..limit-1];
                break;
            }
            # Check for more pages
            if (!response.totalPages || page >= response.totalPages) {
                break;
            }
            ++page;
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
                        response = rest.restGet(path);
                        break;
                    case "POST":
                        response = rest.restPost(path, body);
                        break;
                    case "PUT":
                        response = rest.restPut(path, body);
                        break;
                    case "DELETE":
                        response = rest.restDel(path);
                        break;
                    default:
                        throw "SMARTSHEET-ERROR", sprintf("unsupported HTTP method: %s", method);
                }
                return response.body ?? {};
            } catch (hash<ExceptionInfo> ex) {
                if (retryRequest(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the Smartsheet API error message if available
    /** Smartsheet errors use a consistent flat envelope: \c {"errorCode": &lt;int&gt;, "message": "...",
        "refId": "...", "detail": {...}}. \c errorCode is a Smartsheet-specific numeric identifier
        (e.g. \c 1002 invalid token, \c 1006 not found, \c 1012 missing required attribute, \c 1133
        non-unique column titles). \c detail is a context hash whose keys vary by error (e.g.
        \c {"columnTitle": "FIRST COLUMN"}). \c refId is skipped — useful for support but noise in
        the typical dev error message.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex) {
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        string desc = ex.desc;
        auto body = arg.body;
        if (body.typeCode() != NT_HASH) {
            return desc;
        }
        *string message = DataProvider::DataProviderErrorUtil::firstStringAt(body, ("message",));
        if (!message.val()) {
            return desc;
        }
        string primary = message;
        auto error_code = body.errorCode;
        if (error_code.typeCode() == NT_INT) {
            primary += sprintf(" (errorCode: %d)", error_code);
        } else if (error_code.typeCode() == NT_STRING && error_code.val()) {
            primary += sprintf(" (errorCode: %s)", error_code);
        }
        desc += ": " + primary;

        if (body.detail.typeCode() == NT_HASH && body.detail) {
            list<string> parts = ();
            foreach string k in (keys body.detail) {
                auto v = body.detail{k};
                string vstr = v.typeCode() == NT_STRING ? v : sprintf("%y", v);
                push parts, sprintf("%s: %s", k, vstr);
            }
            if (parts) {
                desc += " [" + join("; ", parts) + "]";
            }
        }
        return desc;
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
        # Retry on rate limit errors (HTTP 429) - Smartsheet recommends waiting 60 seconds
        if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 429) {
            ++retries;
            *string retry_after = ex.arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : 60;
            if (wait_secs < 1 || wait_secs > 120) {
                wait_secs = 60;
            }
            sleep(wait_secs * 1000ms);
            return True;
        }
        return False;
    }

    #! Builds a query string from a hash of parameters
    static string buildQueryString(hash<auto> params) {
        list<string> parts = ();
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
            "sheets": True,
            "workspaces": True,
            "folders": True,
            "reports": True,
            "users": True,
            "groups": True,
        };
    }

    #! Returns reference data of the given kind if available
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type,
            *hash<auto> action_opts) {
        switch (type) {
            case "sheets": return getReferenceSheets();
            case "workspaces": return getReferenceWorkspaces();
            case "folders": return getReferenceFolders();
            case "reports": return getReferenceReports();
            case "users": return getReferenceUsers();
            case "groups": return getReferenceGroups();
        }
    }

    #! Returns available sheets for reference data
    private *list<hash<AllowedValueInfo>> getReferenceSheets() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> sheets = fetchAllPages("sheets", "data", NOTHING, 200);
            foreach hash<auto> sheet in (sheets) {
                rv += <AllowedValueInfo>{
                    "display_name": sheet.name,
                    "short_desc": string(sheet.id),
                    "desc": sprintf("%s (ID: %s)", sheet.name, sheet.id),
                    "value": string(sheet.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch sheets reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available workspaces for reference data
    private *list<hash<AllowedValueInfo>> getReferenceWorkspaces() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> workspaces = fetchWorkspaces(200);
            foreach hash<auto> ws in (workspaces) {
                rv += <AllowedValueInfo>{
                    "display_name": ws.name,
                    "short_desc": string(ws.id),
                    "desc": sprintf("%s (ID: %s)", ws.name, ws.id),
                    "value": string(ws.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch workspaces reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available folders for reference data
    private *list<hash<AllowedValueInfo>> getReferenceFolders() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("home/folders");
            if (response.data) {
                foreach hash<auto> folder in (response.data) {
                    rv += <AllowedValueInfo>{
                        "display_name": folder.name,
                        "short_desc": string(folder.id),
                        "desc": sprintf("%s (ID: %s)", folder.name, folder.id),
                        "value": string(folder.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch folders reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available reports for reference data
    private *list<hash<AllowedValueInfo>> getReferenceReports() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> reports = fetchAllPages("reports", "data", NOTHING, 200);
            foreach hash<auto> report in (reports) {
                rv += <AllowedValueInfo>{
                    "display_name": report.name,
                    "short_desc": string(report.id),
                    "desc": sprintf("%s (ID: %s)", report.name, report.id),
                    "value": string(report.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch reports reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available users for reference data
    private *list<hash<AllowedValueInfo>> getReferenceUsers() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            list<hash<auto>> users = fetchAllPages("users", "data", NOTHING, 200);
            foreach hash<auto> user in (users) {
                string display = user.firstName && user.lastName
                    ? sprintf("%s %s (%s)", user.firstName, user.lastName, user.email)
                    : user.email;
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": string(user.id),
                    "value": string(user.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch users reference data: %s",
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns available groups for reference data
    private *list<hash<AllowedValueInfo>> getReferenceGroups() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet("groups");
            if (response.data) {
                foreach hash<auto> group in (response.data) {
                    rv += <AllowedValueInfo>{
                        "display_name": group.name,
                        "short_desc": string(group.id),
                        "desc": sprintf("%s (ID: %s)", group.name, group.id),
                        "value": string(group.id),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "Failed to fetch groups reference data: %s",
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
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

} # namespace SmartSheetDataProvider
