# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FhirRestConnection.qc @brief FHIR REST connection provider implementation

/*  FhirRestConnection.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %FhirRestClient namespace holds all public definitions in the %FhirRestClient module
public namespace FhirRestClient {

#! Class for FHIR REST connections; returns @ref FhirRestClient and (from \c getAsync()) @ref FhirRestClientIo objects
/** This class implements all options of @ref RestClient::RestConnection

    @see @ref FhirRestClient::FhirRestClient::constructor() for more information
*/
public class FhirRestConnection inherits RestClient::RestConnection {
    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("FhirRestClient",
            "FhirRestConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "FHIR REST connection",
            "short_desc": "A connection to a FHIR REST server",
            "desc": "A connection to a FHIR REST server using JSON resources",
            "cls": Class::forName("FhirRestClient::FhirRestConnection"),
            "schemes": {
                "fhirs": True,
                "fhir": True,
            },
            "base_scheme_map": {
                "https": "fhirs",
                "http": "fhir",
            },
            "options": RestConnection::ConnectionScheme.options + {
                "data": connection_option_override(RestConnection::ConnectionScheme.options."data", {
                    "default_value": FhirRestClientBase::DefaultData,
                }),
                "error_passthru": connection_option_override(
                    RestConnection::ConnectionScheme.options."error_passthru", {
                        "default_value": True,
                    }),
                "headers": connection_option_override(RestConnection::ConnectionScheme.options."headers", {
                    "default_value": FhirRestClientBase::DefaultHeaders,
                }),
                "no_charset": <ConnectionOptionInfo>{
                    "display_name": "No charset in Content-Type?",
                    "short_desc": "Do not append a charset parameter to request Content-Type headers",
                    "type": "bool",
                    "desc": "If `True`, no charset parameter is appended to request Content-Type headers",
                    "default_value": True,
                },
                "ping_headers": connection_option_override(RestConnection::ConnectionScheme.options."ping_headers", {
                    "default_value": FhirRestClientBase::DefaultHeaders,
                }),
                "ping_method": connection_option_override(RestConnection::ConnectionScheme.options."ping_method", {
                    "default_value": FhirRestClientBase::DefaultPingMethod,
                }),
                "ping_path": connection_option_override(RestConnection::ConnectionScheme.options."ping_path", {
                    "default_value": FhirRestClientBase::DefaultPingPath,
                }),
            },
            "metadata": {
                "standard": "HL7 FHIR",
                "resource_format": FhirRestClientBase::MimeTypeFhirJson,
                "initial_version": "R4",
            },
        });
    }

    #! Creates the FhirRestConnection object
    /** @param name connection name
        @param description connection description
        @param url FHIR REST URL using \c fhir, \c fhirs, \c http, or \c https
        @param attributes optional connection attributes
        @param options optional connection options
        @throw CONNECTION-ERROR if the underlying REST connection cannot be initialized
    */
    constructor(string name, string description, string url, hash<auto> attributes = {},
            hash<auto> options = {})
            : RestConnection(name, description, url, attributes, options) {
    }

    #! Creates the object from a serialized connection hash
    /** @param config serialized connection configuration
        @param attr optional connection attributes
        @throw CONNECTION-ERROR if the underlying REST connection cannot be initialized
    */
    constructor(hash<auto> config, *hash<auto> attr) : RestConnection(config, attr) {
    }

    #! returns \c "fhir"
    /** @return static connection type name
    */
    string getType() {
        return "fhir";
    }

    #! Returns a data provider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a \c FhirRestDataProvider object for this connection; a connection with an API description
        (options \c swagger, \c openapi3, or \c validator) returns the data provider for this description instead
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        if (opts.validator || opts.swagger || opts.openapi3) {
            # the data provider for the API description of the connection
            return RestConnection::getDataProvider(constructor_options);
        }
        # to avoid circular dependencies, this object loads the FhirRestDataProvider module and creates the data
        # provider object dynamically
        load_module("FhirRestDataProvider");
        return create_object("FhirRestDataProvider::FhirRestDataProvider", getAsync());
    }

    #! Returns connection options
    /** @param rtopts optional runtime option overrides
        @return normalized FHIR REST client options for a concrete connection instance
    */
    *hash<auto> getConnectionOptions(*hash<auto> rtopts) {
        return FhirRestClientBase::getOptions(RestConnection::getConnectionOptions(rtopts));
    }

    #! returns a @ref FhirRestClient object
    /** @param connect if True, then connect before returning the client
        @param rtopts optional runtime option overrides
        @return FHIR REST client implementation for this connection
    */
    private FhirRestClient getImpl(bool connect = True, *hash<auto> rtopts) {
        return new FhirRestClient(getClientCreationOptions(rtopts), !connect);
    }

    #! returns a @ref FhirRestClientIo object
    /** @param connect ignored; \c RestClientIo connections are established when requests are made
        @param rtopts optional runtime option overrides
        @return asynchronous FHIR REST client implementation for this connection
    */
    private FhirRestClientIo getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return new FhirRestClientIo(getClientCreationOptions(rtopts));
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    /** @return FHIR connection scheme metadata
    */
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }
}

} # namespace FhirRestClient
