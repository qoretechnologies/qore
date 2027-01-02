# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore LemlistDataProvider module definition

/*  LemlistDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the LemlistDataProvider module
public namespace LemlistDataProvider {

#! Base class for Lemlist data providers
public class LemlistDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Base constructor options for Lemlist data providers
        const BaseConstructorOptions = {
            "lemlistrestclient": <DataProviderOptionInfo>{
                "display_name": "Lemlist REST client",
                "short_desc": "The LemlistRestClientIo object",
                "type": AbstractDataProviderType::get(new Type("LemlistRestClient::LemlistRestClientIo")),
                "desc": "The `LemlistRestClientIo` object to use for API calls",
            },
            "lemlistrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Lemlist REST client options",
                "short_desc": "Options for creating a LemlistRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `LemlistRestClientIo` object if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "Lemlist API key",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Lemlist API key for authentication (used as Basic Auth password with empty username)",
                "sensitive": True,
                "required": True,
            },
        };
    }

    private {
        #! The REST client object for API calls
        LemlistRestClient::LemlistRestClientIo rest;

        #! The connection object, if applicable
        *LemlistRestClient::LemlistRestConnection conn;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(LemlistRestClient::LemlistRestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object with a connection
    constructor(LemlistRestClient::LemlistRestConnection conn) {
        self.conn = conn;
        rest = conn.getAsync();
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.lemlistrestclient) {
            rest = copts.lemlistrestclient;
        } else {
            hash<auto> client_opts = copts.lemlistrestclient_options ?? {};
            if (copts.apikey) {
                client_opts.apikey = copts.apikey;
            }
            rest = new LemlistRestClient::LemlistRestClientIo(client_opts);
        }
    }

    #! Returns the REST client
    LemlistRestClient::LemlistRestClientIo getRestClient() {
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
    *LemlistRestClient::LemlistRestConnection getConnection() {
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
        # the owner check, then the REST client (read once here), which gets the logger only if the caller may give it
        # to it, and the logger of the provider, which its child providers get: all or nothing (qore#9623)
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Makes a GET request to the Lemlist API
    /** @param path the API path (the REST client adds version=v2 if the request needs it)
        @param params optional query parameters
        @return the response body

        @throw LEMLIST-API-ERROR if the response indicates an error
    */
    auto doGet(string path, *hash<auto> params) {
        string url = path;
        if (params) {
            url += (path =~ /\?/ ? "&" : "?") + buildQueryString(params);
        }
        hash<auto> response = rest.restGet(url);
        checkResponse(response);
        return response.body;
    }

    #! Makes a POST request to the Lemlist API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw LEMLIST-API-ERROR if the response indicates an error
    */
    auto doPost(string path, *hash<auto> body) {
        hash<auto> response = rest.restPost(path, body);
        checkResponse(response);
        return response.body;
    }

    #! Makes a PATCH request to the Lemlist API
    /** @param path the API path
        @param body the request body
        @return the response body

        @throw LEMLIST-API-ERROR if the response indicates an error
    */
    auto doPatch(string path, *hash<auto> body) {
        hash<auto> response = rest.restPatch(path, body);
        checkResponse(response);
        return response.body;
    }

    #! Makes a DELETE request to the Lemlist API
    /** @param path the API path
        @return the response body

        @throw LEMLIST-API-ERROR if the response indicates an error
    */
    auto doDelete(string path) {
        hash<auto> response = rest.restDel(path, NOTHING);
        checkResponse(response);
        return response.body;
    }

    #! Builds a query string from a hash of parameters
    private string buildQueryString(hash<auto> params) {
        list<string> parts;
        foreach string key in (keys params) {
            auto val = params{key};
            if (exists val) {
                # Preserve @ in values - Lemlist API doesn't accept %40 encoding in query params
                string encoded = replace(encode_url(string(val), True), "%40", "@");
                parts += sprintf("%s=%s", key, encoded);
            }
        }
        return parts.join("&");
    }

    #! Returns a hash of supported reference data types for dropdown support
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "campaigns": True,
            "leads": True,
            "tasks": True,
        };
    }

    #! Returns reference data for dropdown support
    list<hash<AllowedValueInfo>> getReferenceDataImpl(string ref_type, *hash<auto> options) {
        switch (ref_type) {
            case "campaigns":
                return getReferenceCampaigns();
            case "leads":
                return getReferenceLeads(options);
            case "tasks":
                return getReferenceTasks();
        }
        throw "UNSUPPORTED-REFERENCE-DATA", sprintf("unsupported reference data type %y", ref_type);
    }

    #! Returns reference data for campaigns
    private list<hash<AllowedValueInfo>> getReferenceCampaigns() {
        list<hash<AllowedValueInfo>> rv = ();
        auto response = doGet("/campaigns");
        list<auto> campaigns = response.typeCode() == NT_LIST ? response
            : (response.campaigns.typeCode() == NT_LIST ? response.campaigns : ());
        foreach auto campaign in (campaigns) {
            string id = string(campaign._id ?? campaign.id ?? "");
            string name = campaign.name ?? id;
            if (id) {
                rv += <AllowedValueInfo>{
                    "display_name": name,
                    "value": id,
                };
            }
        }
        return rv;
    }

    #! Returns reference data for leads
    private list<hash<AllowedValueInfo>> getReferenceLeads(*hash<auto> options) {
        list<hash<AllowedValueInfo>> rv = ();
        # Leads require a campaignId; use one from options if provided
        *string campaign_id = options.campaignId;
        if (!campaign_id) {
            # Without a campaign, return empty list - leads are campaign-scoped
            return rv;
        }
        auto response = doGet(sprintf("/campaigns/%s/leads", encode_url(campaign_id, True)), {"limit": 100});
        list<auto> leads = response.typeCode() == NT_LIST ? response
            : (response.leads.typeCode() == NT_LIST ? response.leads : ());
        foreach auto lead in (leads) {
            string id = string(lead._id ?? lead.email ?? "");
            string email = string(lead.email ?? id);
            list<string> name_parts = select (lead.firstName, lead.lastName), $1;
            string name = (name_parts ? (name_parts.join(" ") + " ") : "") + "<" + email + ">";
            if (id) {
                rv += <AllowedValueInfo>{
                    "display_name": name,
                    "value": id,
                };
            }
        }
        return rv;
    }

    #! Returns reference data for tasks
    private list<hash<AllowedValueInfo>> getReferenceTasks() {
        list<hash<AllowedValueInfo>> rv = ();
        auto response = doGet("/tasks", {"limit": 100});
        list<auto> tasks;
        if (response.typeCode() == NT_LIST) {
            tasks = response;
        } else if (response.tasks.typeCode() == NT_LIST) {
            tasks = response.tasks;
        } else if (response.data.typeCode() == NT_LIST) {
            tasks = response.data;
        } else if (response.items.typeCode() == NT_LIST) {
            tasks = response.items;
        }
        foreach auto task in (tasks) {
            string id = string(task._id ?? task.id ?? "");
            string label = sprintf("%s (%s)", task.type ?? "task", id);
            if (id) {
                rv += <AllowedValueInfo>{
                    "display_name": label,
                    "value": id,
                };
            }
        }
        return rv;
    }

    #! Checks the Lemlist API response for errors
    /** @param response the API response hash

        @throw LEMLIST-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        if (response.status_code >= 400) {
            string err_msg;
            if (response.body.message) {
                err_msg = response.body.message;
            } else if (response.body.error) {
                err_msg = response.body.error;
            } else {
                err_msg = sprintf("Lemlist API error (HTTP %d)", response.status_code);
            }
            throw "LEMLIST-API-ERROR", err_msg, response.body;
        }
    }

    #! Fetches all pages from an offset-paginated Lemlist GET endpoint
    /** The \c pagination information of a response decides if there are more pages.  A response without it (a bare
        list) is the last one if it has fewer records than requested; the page size is never above the API's maximum.
        No more pages are requested when there are enough matching records for \c limit and \c offset.
    */
    private list<hash<auto>> fetchAllPages(string path, string result_key, *hash<auto> base_params,
            *hash<auto> where_cond, *hash<auto> search_options, *hash<string, AbstractDataField> record_type,
            *string alt_key) {
        if (exists search_options.limit && search_options.limit == 0) {
            return ();
        }
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        if (exists target && target == 0) {
            return ();
        }
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int page_size = (fetch_limit && fetch_limit < DefaultPageSize) ? fetch_limit : DefaultPageSize;
        int offset = 0;
        list<hash<auto>> records = ();
        int matched = 0;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            hash<auto!> params = (base_params ?? {}) + {"limit": page_size};
            if (offset) {
                params.offset = offset;
            }
            auto response = doGet(path, params);
            list<hash<auto>> page_recs = ();
            if (response.typeCode() == NT_LIST) {
                page_recs = response;
            } else if (response.typeCode() == NT_HASH) {
                if (response{result_key}.typeCode() == NT_LIST) {
                    page_recs = response{result_key};
                } else if (alt_key && response{alt_key}.typeCode() == NT_LIST) {
                    page_recs = response{alt_key};
                }
            }
            if (page_recs) {
                records += page_recs;
                if (exists target) {
                    matched += AbstractDataProvider::countMatchingRecords(page_recs, where_cond, record_type);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (response.typeCode() == NT_HASH && response.pagination.typeCode() == NT_HASH) {
                if (exists response.pagination.hasMore) {
                    if (!response.pagination.hasMore) {
                        break;
                    }
                } else if (exists response.pagination.nextPage) {
                    if (!response.pagination.nextPage) {
                        break;
                    }
                } else if (exists response.pagination.totalPages && exists response.pagination.currentPage) {
                    if (int(response.pagination.currentPage) >= int(response.pagination.totalPages)) {
                        break;
                    }
                } else if (!page_recs) {
                    break;
                }
                if (!page_recs.size()) {
                    throw "PAGINATION-ERROR", sprintf("Lemlist API returned an empty page for %s while pagination "
                        "indicates more records; cannot determine next offset", path);
                }
                offset += page_recs.size();
            } else {
                # the page size is never above the maximum of the API, so a page with fewer records is the last one
                if (page_recs.size() < page_size) {
                    break;
                }
                offset += page_recs.size();
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(offset), ++page_num);
        }
        return records;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}

} # namespace LemlistDataProvider
