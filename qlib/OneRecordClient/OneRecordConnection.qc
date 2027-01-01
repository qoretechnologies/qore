# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file OneRecordConnection.qc @brief ONE Record connection provider implementation

/*  OneRecordConnection.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %OneRecordClient namespace holds all public definitions in the %OneRecordClient module
public namespace OneRecordClient {

#! Class for ONE Record client connections; returns @ref OneRecordClient objects
/** supports the following options:
    - \c "connect_timeout": connection timeout to use in milliseconds (default: 30000)
    - \c "timeout": transfer timeout to use in milliseconds (default: 60000)
    - \c "proxy": the URL of an HTTP proxy, ex: \c "http://user:pass@proxy:8080"; all connections are made through it
    - the TLS client options of @ref ConnectionProvider::HttpConnection "HttpConnection" (the CA certificates, the
      trust store, the pinned certificate, the client certificate and key, and the verification settings), which the
      client takes for the origin of the connection's URL (qore#9130)

    @see @ref OneRecordClient::OneRecordClient "OneRecordClient::constructor()" for more
    information on the above options

    @since json 1.12
*/
public class OneRecordConnection inherits ConnectionProvider::HttpBasedConnection {
    public {
        #! Real options for creating the ONE Record client
        hash<auto> real_opts;

        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("OneRecordClient",
            "OneRecordConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "ONE Record connection",
            "short_desc": "A connection to an IATA ONE Record server",
            "desc": "A connection to an IATA ONE Record server for air cargo data sharing via "
                "REST/JSON-LD",
            "cls": Class::forName("OneRecordClient::OneRecordConnection"),
            "options": HttpConnection::ConnectionScheme.options - HttpConnection::HttpClientIoUnsupportedOptionNames,
            "schemes": {
                "onerecords": True,
                "onerecord": True,
            },
            "base_scheme_map": {
                "https": "onerecords",
                "http": "onerecord",
            },
        });
    }

    #! Creates the OneRecordConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes. See below
        @param options connection options

        See \c AbstractConnection::constructor() for \c attributes and \c options reference.
    */
    constructor(string name, string description, string url, hash<auto> attributes = {},
            hash<auto> options = {})
            : HttpBasedConnection(name, description, url, attributes, options) {
        real_opts = {"url": real_url} + opts;
    }

    #! Creates the object from the arguments
    /** @param config with the following keys:
        - name (required string): the connection name
        - display_name (optional string): the display name
        - short_desc (optional string): a short description in plain text
        - desc (optional string): a long description with markdown formatting
        - url (required string): the connection URL
        - opts (optional hash): connection options
        - logger (optional LoggerInterface object): logger for the connection
        @param attr optional connection attributes

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
    */
    constructor(hash<auto> config, *hash<auto> attr) : HttpBasedConnection(config, attr) {
        real_opts = {"url": real_url} + opts;
    }

    #! returns \c "onerecord"
    string getType() {
        return "onerecord";
    }

    #! returns a @ref OneRecordClient object
    /** @param connect if \c True, then the server info is fetched on connection
        @param rtopts this connection type does not accept any runtime options, so this parameter
        is ignored

        @return a @ref OneRecordClient object
    */
    private OneRecordClient getImpl(bool connect = True, *hash<auto> rtopts) {
        # Convert onerecord/onerecords URL to http/https
        string http_url = real_opts.url;
        if (http_url =~ /^onerecord:/) {
            http_url = regex_subst(http_url, "^onerecord:", "http:");
        } else if (http_url =~ /^onerecords:/) {
            http_url = regex_subst(http_url, "^onerecords:", "https:");
        }

        hash<auto> client_opts = bindEnvReferences(real_opts) - "url";
        client_opts.url = http_url;

        # the TLS client, proxy, and HTTP options of the connection (qore#9130, qore#9722, qore#9749)
        hash<OneRecordClientOptions> opts = cast<hash<OneRecordClientOptions>>({
            "connect_timeout": client_opts.connect_timeout,
            "timeout": client_opts.timeout,
            "proxy": client_opts.proxy,
            "headers": client_opts.headers,
            "max_response_body_size": client_opts.max_response_body_size,
            "sensitive_headers": client_opts.sensitive_headers,
            "max_redirects": client_opts.max_redirects,
            "redirect_passthru": client_opts.redirect_passthru,
            "assume_encoding": client_opts.assume_encoding,
            "http_version": client_opts.http_version,
            "username": client_opts.username,
            "password": client_opts.password,
        } + HttpClientIo::http_client_tls_client_options(client_opts));
        OneRecordClient client(http_url, opts);

        if (connect) {
            client.getServerInfo();
        }

        return client;
    }

    #! Returns a ONE Record client backed by HttpClientIo
    /** @param connect if \c True, then server information is fetched before returning
        @param rtopts this connection type does not accept runtime options

        @return an async-I/O-capable @ref OneRecordClient object
    */
    private OneRecordClient getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return getImpl(connect, rtopts);
    }

    #! Returns @ref False: the client is an asynchronous one, which reads its CA certificates when it connects
    private bool syncClientNeedsFileAccess() {
        return False;
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns @ref True "True": the clients replace the environment variable references in the file locations
    private bool keepsEnvReferences() {
        return True;
    }
}

} # namespace OneRecordClient
