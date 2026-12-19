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
        self.webhook_signing_key = rest.getConstructorOptions().password;
        # the key is the client's, which can be lent to the calling code: the provider has no owner, so that restricted
        # code is refused the key (qore#7945)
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
        webhook_signing_key = conn_opts.apikey;
    }

    #! Creates the object with options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", BaseConstructorOptions, options);
        if (copts.mailgunrestclient) {
            rest = copts.mailgunrestclient;
        } else {
            hash<auto> client_opts = copts.mailgunrestclient_options ?? {};
            if (copts.apikey) {
                client_opts.apikey = copts.apikey;
                # Store API key as webhook signing key (can be overridden)
                webhook_signing_key = copts.apikey;
            }
            if (copts.api_region) {
                client_opts.api_region = copts.api_region;
            }
            if (copts.api_domain) {
                client_opts.api_domain = copts.api_domain;
            }
            rest = new MailgunRestClient::MailgunRestClientIo(client_opts);
        }
        api_domain = copts.api_domain;
    }

    #! Returns the REST client
    MailgunRestClient::MailgunRestClientIo getRestClient() {
        return rest;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** Restricted code that is lent the provider is refused its connection and credentials, while restricted code
            that created it gets them (see
            @ref ConnectionProvider::AbstractConnection::checkCallerMayReceiveConnection() "the caller check"); a copy
            keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it, which holds what was serialized
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the connection, if any
    /** @throw PERMISSION-DENIED the calling code is restricted and did not create the provider: a data provider does
        not give restricted code that it is lent the connection that it was created from (see
        @ref ConnectionProvider::AbstractConnection::checkCallerMayReceiveConnection() "the caller check")
    */
    *MailgunRestClient::MailgunRestConnection getConnection() {
        if (ConnectionProvider::AbstractConnection::checkCallerMayReceiveConnection(secret_owner, "connection")) {
            SandboxManager::checkSecretAccess(secret_owner, "connection");
        }
        return conn;
    }

    #! Returns the configured API domain
    *string getApiDomain() {
        return api_domain;
    }

    #! Returns the webhook signing key
    /** Used for verifying Mailgun webhook signatures. Defaults to the API key.

        @throw PERMISSION-DENIED the calling code is restricted and did not create the provider: a data provider does
        not give restricted code that it is lent the credentials of the connection that it was created from (see
        @ref ConnectionProvider::AbstractConnection::checkCallerMayReceiveConnection() "the caller check"); a provider
        created from a client, as the child providers are, takes the key from the client, which can be lent, so it
        refuses all restricted code
    */
    *string getWebhookSigningKey() {
        if (ConnectionProvider::AbstractConnection::checkCallerMayReceiveConnection(secret_owner,
                "webhook signing key")) {
            SandboxManager::checkSecretAccess(secret_owner, "webhook signing key");
        }
        return webhook_signing_key;
    }

    #! Sets the webhook signing key
    /** @param key the webhook signing key (if different from API key)
    */
    setWebhookSigningKey(string key) {
        webhook_signing_key = key;
    }

    #! Sets the logger for the data provider
    setLogger(*LoggerInterface logger) {
        rest.setLogger(logger);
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
        @debug(log(LoggerLevel::DEBUG, "doGet: GET %s with params: %y", path, http_mask_value(params)));
        string url = path;
        if (params) {
            url += "?" + buildQueryString(params);
        }
        hash<auto> response = rest.restGet(url);
        checkResponse(response);
        @debug(log(LoggerLevel::DEBUG, "doGet: success, response keys: %y", keys response.body));
        return response.body;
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
        @debug(log(LoggerLevel::DEBUG, "doPost: POST %s with body: %y", path, http_mask_value(body)));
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
        @debug(log(LoggerLevel::DEBUG, "doPostFormEncoded: POST %s with body: %y", path, http_mask_value(body)));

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

        @debug(log(LoggerLevel::DEBUG, "doPostFormEncoded: encoded body: %s", http_mask_value(encoded_body)));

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
        @debug(log(LoggerLevel::DEBUG, "doPostMultipart: POST %s with body: %y, attachments: %d",
            path, http_mask_value(body), attachments ? attachments.size() : 0));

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
        @debug(log(LoggerLevel::DEBUG, "doPut: PUT %s with body: %y", path, http_mask_value(body)));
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
        @assert(path.val(), "API path cannot be empty");
        @assert(rest, "REST client must be initialized before making API calls");
        @debug(log(LoggerLevel::DEBUG, "doDelete: DELETE %s", path));
        hash<auto> response = rest.restDel(path, NOTHING);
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
            hash<auto> response = doGet(ApiV3 + "/domains", {"limit": DefaultPageSize});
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
}

} # namespace MailgunDataProvider
