# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MailgunDataProvider module definition

/*  MailgunDataProviderBase.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the MailgunDataProvider module
public namespace MailgunDataProvider {

#! Base class for Mailgun data providers
public class MailgunDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! API version prefix for most Mailgun endpoints
        const ApiV3 = "/v3";

        #! API version prefix for email validation endpoint
        const ApiV4 = "/v4";

        #! Base constructor options for Mailgun data providers
        const BaseConstructorOptions = {
            "mailgunrestclient": <DataProviderOptionInfo>{
                "display_name": "Mailgun REST client",
                "short_desc": "The MailgunRestClientIo object",
                "type": AbstractDataProviderType::get(new Type("MailgunRestClient::MailgunRestClientIo")),
                "desc": "The `MailgunRestClientIo` object to use for API calls",
            },
            "mailgunrestclient_options": <DataProviderOptionInfo>{
                "display_name": "Mailgun REST client options",
                "short_desc": "Options for creating a MailgunRestClientIo",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "Options for creating a `MailgunRestClientIo` object if one is not provided directly",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
            "apikey": <DataProviderOptionInfo>{
                "display_name": "API key",
                "short_desc": "Mailgun API key",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Mailgun API key for authentication",
                "sensitive": True,
                "required": True,
            },
            "api_region": <DataProviderOptionInfo>{
                "display_name": "API region",
                "short_desc": "Mailgun API region",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The Mailgun API region (US or EU)",
                "required": True,
                "default_value": MailgunRestClient::MailgunRestClientBase::DefaultApiRegion,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "US",
                        "display_name": "United States",
                        "desc": "US API endpoint - https://api.mailgun.net",
                    },
                    <AllowedValueInfo>{
                        "value": "EU",
                        "display_name": "European Union",
                        "desc": "EU API endpoint - https://api.eu.mailgun.net",
                    },
                ),
            },
            "api_domain": <DataProviderOptionInfo>{
                "display_name": "Sending domain",
                "short_desc": "Mailgun sending domain",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "The Mailgun sending domain to use for email operations (e.g., mg.example.com)",
                "ref_data": "domains",
            },
        };
    }

    private {
        #! The REST client object for API calls
        MailgunRestClient::MailgunRestClientIo rest;

        #! The connection object, if applicable
        *MailgunRestClient::MailgunRestConnection conn;

        #! The default domain for API calls
        *string api_domain;

        #! The webhook signing key (defaults to API key)
        *string webhook_signing_key;

        #! True if the webhook signing key is a key of its own, False if it is the API key
        bool has_signing_key = False;

        #! True if code set the webhook signing key, so that it is not the one of the connection or of the client
        bool signing_key_set = False;
    }

    #! Creates the object with no arguments for child classes
    private constructor() {
    }

    #! Creates the object with a REST client
    constructor(MailgunRestClient::MailgunRestClientIo rest, *string api_domain) {
        @assert(rest, "REST client cannot be null");
        self.rest = rest;
        self.api_domain = api_domain;
        # Default webhook signing key to the API key from the REST client, which is the HTTP basic
        # authentication password
        hash<auto> rest_opts = rest.getConstructorOptions();
        initSigningKey(rest_opts, rest_opts.password);
        # the key is the client's: the provider has no owner of its own (qore#7945)
        remove secret_owner;
    }

    #! Creates the object with a connection
    constructor(MailgunRestClient::MailgunRestConnection conn) {
        @assert(conn, "connection cannot be null");
        self.conn = conn;
        rest = conn.getAsync();
        @assert(rest, "REST client from connection cannot be null");
        # Get options from connection
        hash<auto> conn_opts = conn.getConnectionOptions();
        api_domain = conn_opts.api_domain;
        initSigningKey(conn_opts, conn_opts.apikey);
    }

    #! Creates the object with options
    /** The \c apikey option is only required if neither the \c mailgunrestclient option nor an API key in the
        \c mailgunrestclient_options option is given.  The webhook signing key is the \c webhook_signing_key option of
        the REST client, if it has a value, or the \c apikey option, if given, or the API key of the REST client; the
        domain and the region are those of the REST client's options unless they are given.  An option without a value
        counts as not given
    */
    constructor(*hash<auto> options) {
        hash<string, hash<DataProviderOptionInfo>> supported = BaseConstructorOptions;
        # plain copies: a key that a typed hash of the caller does not have cannot be read from it
        hash<auto> opts += options;
        hash<auto> client_opts;
        if (opts.mailgunrestclient_options.typeCode() == NT_HASH) {
            client_opts += opts.mailgunrestclient_options;
        }
        if (opts.mailgunrestclient || client_opts.apikey) {
            supported.apikey.required = False;
        }
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", supported, opts);
        if (copts.mailgunrestclient) {
            rest = copts.mailgunrestclient;
            hash<auto> rest_opts = rest.getConstructorOptions();
            api_domain = copts.api_domain ? copts.api_domain : rest_opts.api_domain;
            initSigningKey(rest_opts, copts.apikey ? copts.apikey : rest_opts.password);
            if (has_signing_key || !copts.apikey) {
                # the key is the client's: the provider has no owner of its own (qore#7945)
                remove secret_owner;
            }
            return;
        }
        # the default region does not replace the region of the client's options
        if (opts.api_region || !client_opts.api_region) {
            client_opts.api_region = copts.api_region;
        }
        # nor does an option without a value replace the client's
        client_opts += map {$1: copts{$1}}, ("apikey", "api_domain"), copts{$1};
        rest = new MailgunRestClient::MailgunRestClientIo(client_opts);
        initSigningKey(client_opts, client_opts.apikey);
        api_domain = client_opts.api_domain;
    }

    #! Returns the REST client
    MailgunRestClient::MailgunRestClientIo getRestClient() {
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
    *MailgunRestClient::MailgunRestConnection getConnection() {
        return conn;
    }

    #! Returns the configured API domain
    *string getApiDomain() {
        return api_domain;
    }

    #! Returns the webhook signing key
    /** Used for verifying Mailgun webhook signatures.  It is the \c webhook_signing_key option of the connection or of
        the REST client, if it has a value, and the API key otherwise
    */
    *string getWebhookSigningKey() {
        return webhook_signing_key;
    }

    #! Sets the webhook signing key
    /** Child providers that are created afterwards have this key as well, and it stays if the connection changes

        @param key the webhook signing key (if different from API key), without the whitespace around it; without a
        key, every event is refused

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
    */
    setWebhookSigningKey(string key) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the webhook signing key of");
        webhook_signing_key = trim(key);
        has_signing_key = signing_key_set = True;
    }

    #! Updates the REST client, and the connection if the provider was created with one
    /** A trigger that is running verifies the next event with the webhook signing key of the new client.  The domain
        stays as it is, and webhooks that are already registered are not moved, so a trigger has to be started again
        after a change of the domain, the region, or the account

        @param conn the new connection
        @param connobj the new REST client
        @param sign_in the mark of the sign-in of the new connection; see
        @ref DataProvider::AbstractDataProvider::updateConnectionObjects()

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the provider
        @throw SHARED-OBJECT-ERROR the provider is shared (see @ref Qore::SandboxManager::shareObject()
        "SandboxManager::shareObject()"), and the caller may not change it
        @throw UPDATE-CONNECTION-ERROR \a connobj is not a
        @ref MailgunRestClient::MailgunRestClientIo "MailgunRestClientIo" object; nothing is changed
        @throw UPDATE-CONNECTION-UNSUPPORTED the new connection does not have the mark of the provider's sign-in;
        nothing was changed
    */
    updateConnectionObjects(object conn, object connobj, *string sign_in) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the connection of");
        checkConnectionSignIn(sign_in);
        if (!(connobj instanceof MailgunRestClient::MailgunRestClientIo)) {
            throw "UPDATE-CONNECTION-ERROR", sprintf("Data provider %y requires a \"MailgunRestClientIo\" object; got "
                "%y instead", self.className(), connobj.className());
        }
        rest = cast<MailgunRestClient::MailgunRestClientIo>(connobj);
        if (self.conn) {
            self.conn = conn instanceof MailgunRestClient::MailgunRestConnection
                ? cast<MailgunRestClient::MailgunRestConnection>(conn)
                : NOTHING;
        }
        if (!signing_key_set) {
            hash<auto> rest_opts = rest.getConstructorOptions();
            initSigningKey(rest_opts, rest_opts.password);
            # the key is the client's: the provider has no owner of its own (qore#7945)
            remove secret_owner;
        }
    }

    #! Sets the webhook signing key from the options of the connection or of the REST client
    /** @param opts the options of the connection or of the REST client
        @param apikey the API key, which is the signing key if the options have none
    */
    private initSigningKey(hash<auto> opts, *string apikey) {
        # a key that was copied can have a line break or blanks around it, and would refuse every event
        string signing_key = trim(opts.webhook_signing_key.toString());
        has_signing_key = signing_key.val();
        webhook_signing_key = has_signing_key ? signing_key : apikey;
    }

    #! Gives a new child provider the webhook signing key of this provider
    /** The child provider has the key of the client otherwise, also if code gave this provider another one

        @param child the child provider

        @return the child provider
    */
    private MailgunDataProviderBase giveSigningKeyTo(MailgunDataProviderBase child) {
        child.webhook_signing_key = webhook_signing_key;
        child.has_signing_key = has_signing_key;
        child.signing_key_set = signing_key_set;
        return child;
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

    #! Makes a GET request to the Mailgun API
    /** @param path the API path
        @param params optional query parameters
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doGet(string path, *hash<auto> params) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doGet: GET %s with values: %y", getLogPath(path), (keys params) ?? ()));
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        hash<auto> response = rest.restGet(url);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doGet: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Encodes an address as one path segment, preserving the literal address separator
    static string addressSegment(string address) {
        string segment = trim(address);
        if (!segment || segment == "." || segment == "..") {
            throw "MAILGUN-ERROR", "Mailing list and member addresses cannot be blank or dot segments";
        }
        return regex_subst(encode_url(address, True), "%40", "@");
    }

    #! Returns an API path for the log, without the query and without the address of a member of a mailing list
    private static string getLogPath(string path) {
        return regex_subst(regex_subst(path, "\\?.*$", ""), "/members/(?!pages$).+$", "/members/<address>");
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

    #! Makes a POST request to the Mailgun API
    /** @param path the API path
        @param body the request body
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doPost(string path, *hash<auto> body) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPost: POST %s with values: %y", path, keys body));
        hash<auto> response = rest.restPost(path, body);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPost: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a form-encoded POST request to the Mailgun API
    /** Mailgun uses form-encoded POST for most operations.

        @param path the API path
        @param body the request body hash
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doPostFormEncoded(string path, *hash<auto> body) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPostFormEncoded: POST %s with values: %y", path, keys body));

        # Build form-encoded body string
        string encoded_body = "";
        if (body) {
            list<string> parts;
            foreach string key in (keys body) {
                auto val = body{key};
                if (exists val) {
                    if (val.typeCode() == NT_LIST) {
                        # Handle list values (e.g., multiple 'to' addresses)
                        foreach auto item in (val) {
                            parts += sprintf("%s=%s", encode_url(key, True), encode_url(string(item), True));
                        }
                    } else {
                        parts += sprintf("%s=%s", encode_url(key, True), encode_url(string(val), True));
                    }
                }
            }
            encoded_body = parts.join("&");
        }

        @debug(log(LoggerLevel::DEBUG, "doPostFormEncoded: encoded body: %d bytes", encoded_body.size()));

        # Set Content-Type header and send the encoded body as-is; the client is shared, so the body is sent
        # with a raw request instead of changing the serialization of the client
        hash<auto> headers = {
            "Content-Type": "application/x-www-form-urlencoded",
        };

        hash<auto> response = rest.restDoRawRequest("POST", path, encoded_body, headers);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPostFormEncoded: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a multipart form POST request to the Mailgun API
    /** Used for sending emails with potential attachments.

        @param path the API path
        @param body the request body hash
        @param attachments optional list of attachment hashes with 'filename', 'content', and optional 'content_type'
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doPostMultipart(string path, hash<auto> body, *list<hash<auto>> attachments) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPostMultipart: POST %s with values: %y, attachments: %d", path, keys body,
            attachments ? attachments.size() : 0));

        # Build multipart form data message
        Mime::MultiPartFormDataMessage msg();

        # Add form fields
        foreach string key in (keys body) {
            auto val = body{key};
            if (exists val) {
                if (val.typeCode() == NT_LIST) {
                    # Handle list values (e.g., multiple 'to' addresses)
                    foreach auto item in (val) {
                        msg.addPart(string(item), key);
                    }
                } else {
                    msg.addPart(string(val), key);
                }
            }
        }

        # Add attachments if provided
        if (attachments) {
            foreach hash<auto> attachment in (attachments) {
                msg.addPart(attachment.content, "attachment",
                    attachment.filename,
                    attachment.content_type ?? "application/octet-stream");
            }
        }

        # Send multipart request
        hash<auto> msgInfo = msg.getMsgAndHeaders();
        hash<auto> response = rest.restDoRawRequest("POST", path, msgInfo.body, msgInfo.hdr);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPostMultipart: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a PUT request to the Mailgun API
    /** @param path the API path
        @param body the request body
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doPut(string path, *hash<auto> body) {
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doPut: PUT %s with values: %y", path, keys body));
        hash<auto> response = rest.restPut(path, body);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doPut: success, response keys: %y", keys response.body));
        return response.body;
    }

    #! Makes a DELETE request to the Mailgun API
    /** @param path the API path
        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    hash<auto> doDelete(string path) {
        @assert(rest, "REST client must be initialized before making API calls");
        return doDeleteWith(rest, path);
    }

    #! Makes a DELETE request to the Mailgun API with the given REST client
    /** @param client the REST client for the request
        @param path the API path

        @return the response data

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    private hash<auto> doDeleteWith(MailgunRestClient::MailgunRestClientIo client, string path) {
        @assert(path.val(), "API path cannot be empty");
        @debug(log(LoggerLevel::DEBUG, "doDelete: DELETE %s", getLogPath(path)));
        hash<auto> response = client.restDel(path, NOTHING);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doDelete: success"));
        return response.body;
    }

    #! Checks the Mailgun API response for errors
    /** @param response the API response hash

        @throw MAILGUN-API-ERROR if the response indicates an error
    */
    private checkResponse(hash<auto> response) {
        # Mailgun API returns error in message field on failure
        if (response.status_code >= 400) {
            string err_msg = response.body.message ?? "Unknown Mailgun API error";
            @debug(log(LoggerLevel::DEBUG, "checkResponse: Mailgun API error: %s (status: %d)",
                err_msg, response.status_code));
            throw "MAILGUN-API-ERROR", err_msg, response.body;
        }
    }

    #! Helper method to get client options from constructor options
    static *hash<auto> getClientOptions(*hash<auto> copts) {
        if (!copts) {
            return;
        }
        hash<auto> rv;
        if (copts.apikey) {
            rv.apikey = copts.apikey;
        }
        if (copts.api_region) {
            rv.api_region = copts.api_region;
        }
        if (copts.api_domain) {
            rv.api_domain = copts.api_domain;
        }
        foreach string key in (keys copts.mailgunrestclient_options) {
            rv{key} = copts.mailgunrestclient_options{key};
        }
        return rv;
    }

    #! Returns information on supported reference data
    /** @return a hash of supported reference data; keys in the hash returned are supported in calls to
        @ref getReferenceData()
    */
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "domains": True,
            "mailing_lists": True,
        };
    }

    #! Returns reference data of the given kind if available
    /** @param type the unique type name of the reference data
        @param action_opts an optional hash of action options when called when working with an app action

        @return a list of allowed values for this data
    */
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "domains": return getReferenceDomains();
            case "mailing_lists": return getReferenceMailingLists();
        }
    }

    #! Returns available domains for reference data
    private *list<hash<AllowedValueInfo>> getReferenceDomains() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(ApiV4 + "/domains", {"limit": DefaultPageSize});
            if (response.items) {
                foreach hash<auto> domain in (response.items) {
                    string display_name = domain.name;
                    string desc = sprintf("%s (State: %s)", domain.name, domain.state ?? "unknown");
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": domain.state ?? "active",
                        "desc": desc,
                        "value": domain.name,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceDomains: error fetching domains: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Returns available mailing lists for reference data
    private *list<hash<AllowedValueInfo>> getReferenceMailingLists() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doGet(ApiV3 + "/lists/pages", {"limit": DefaultPageSize});
            if (response.items) {
                foreach hash<auto> list in (response.items) {
                    string display_name = list.name ?? list.address;
                    string desc = sprintf("%s (%s)", display_name, list.address);
                    rv += <AllowedValueInfo>{
                        "display_name": display_name,
                        "short_desc": list.description ?? list.address,
                        "desc": desc,
                        "value": list.address,
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            @debug(log(LoggerLevel::DEBUG, "getReferenceMailingLists: error fetching mailing lists: %s",
                log_get_masked_exception_desc(ex)));
        }
        return rv;
    }

    #! Fetches pages from a skip/limit paginated Mailgun endpoint (e.g. /v4/domains, /v3/routes)
    private list<hash<auto>> fetchAllPagesSkip(string path, *hash<auto> base_params,
            *hash<auto> where_cond, *hash<auto> search_options, *hash<string, AbstractDataField> record_type) {
        if (exists search_options.limit && search_options.limit == 0) {
            return ();
        }
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        if (exists target && target == 0) {
            return ();
        }
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int page_size = (fetch_limit && fetch_limit < DefaultPageSize) ? fetch_limit : DefaultPageSize;
        int skip = search_options.skip ? int(search_options.skip) : 0;
        list<hash<auto>> records = ();
        int matched = 0;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            hash<auto!> params = (base_params ?? {}) + {"limit": page_size};
            if (skip > 0) {
                params.skip = skip;
            }
            hash<auto> response = doGet(path, params);
            list<hash<auto>> page_items = response.items ?? ();
            if (page_items) {
                records += page_items;
                if (exists target) {
                    matched += AbstractDataProvider::countMatchingRecords(page_items, where_cond, record_type);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (exists response.total_count) {
                int total = int(response.total_count);
                # "skip" is a position in the collection, and the caller can start behind its end
                skip += page_items.size();
                if (skip >= total) {
                    break;
                }
                if (!page_items) {
                    throw "PAGINATION-ERROR", sprintf("Mailgun API returned an empty page for %s at position %d while "
                        "total_count=%d; cannot determine next skip offset", path, skip, total);
                }
            } else {
                # without a total, a page with fewer records than requested is the last one
                if (page_items.size() < page_size) {
                    break;
                }
                skip += page_items.size();
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(skip), ++page_num);
        }
        return records;
    }

    #! Fetches pages from a paging.next URL-paginated Mailgun endpoint (e.g. /v3/lists/pages)
    private list<hash<auto>> fetchAllPagesPaging(string path, *hash<auto> base_params,
            *hash<auto> where_cond, *hash<auto> search_options, *hash<string, AbstractDataField> record_type) {
        if (exists search_options.limit && search_options.limit == 0) {
            return ();
        }
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        if (exists target && target == 0) {
            return ();
        }
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int page_size = (fetch_limit && fetch_limit < DefaultPageSize) ? fetch_limit : DefaultPageSize;
        list<hash<auto>> records = ();
        int matched = 0;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        string cur_path = path;
        *hash<auto> cur_params = (base_params ?? {}) + {"limit": page_size};

        while (True) {
            hash<auto> response = doGet(cur_path, cur_params);
            list<hash<auto>> page_items = response.items ?? ();
            if (page_items) {
                records += page_items;
                if (exists target) {
                    matched += AbstractDataProvider::countMatchingRecords(page_items, where_cond, record_type);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            *string next_url = response.paging.next;
            if (!next_url.val()) {
                break;
            }
            string next_path;
            try {
                hash<UrlInfo> parsed = parse_url(next_url);
                if (!parsed.path.val()) {
                    throw "PAGINATION-ERROR", sprintf("Mailgun API returned paging.next %y without a path",
                        mask_diagnostic_url(next_url));
                }
                next_path = parsed.path;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "PAGINATION-ERROR") {
                    rethrow;
                }
                throw "PAGINATION-ERROR", sprintf("Mailgun API returned malformed paging.next %y: %s: %s",
                    mask_diagnostic_url(next_url), ex.err, ex.desc);
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, next_path, ++page_num);
            cur_path = next_path;
            cur_params = NOTHING;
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

} # namespace MailgunDataProvider
