# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file JsonRpcIoConnection.qc @brief JSON-RPC async I/O connection provider implementation

/*  JsonRpcIoConnection.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! the %JsonRpcClientIo namespace holds all public definitions in the %JsonRpcClientIo module
public namespace JsonRpcClientIo {

#! Class for JSON-RPC async I/O client connections; returns @ref JsonRpcClientIo objects
/** supports the following options:
    - \c "connect_timeout": connection timeout to use in milliseconds (default: 45000)
    - \c "timeout": transfer timeout to use in milliseconds (default: 45000)
    - \c "proxy": the URL of an HTTP proxy, ex: \c "http://user:pass@proxy:8080"; all connections are made through it
    - \c "version": JSON-RPC protocol version (\c "1.0", \c "1.1", or \c "2.0"; default: \c "2.0")

    @see @ref JsonRpcClientIo::JsonRpcClientIo "JsonRpcClientIo::constructor()" for more information
    on the above options
*/
public class JsonRpcIoConnection inherits ConnectionProvider::HttpBasedConnection {
    #! The client creates its connections with HttpClientIo and the creator's proof (qore#7262)
    private bool hasBoundClient() {
        return True;
    }

    public {
        #! Real options for creating the JSON-RPC client
        hash<auto> real_opts;

        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("JsonRpcClientIo",
            "JsonRpcIoConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "JSON-RPC (async I/O) connection",
            "short_desc": "A connection to a JSON-RPC server using async I/O",
            "desc": "A connection to a JSON-RPC server using async I/O via HttpClientIo with automatic "
                "protocol negotiation (HTTP/3, HTTP/2, HTTP/1.1)",
            "cls": Class::forName("JsonRpcClientIo::JsonRpcIoConnection"),
            "options": (HttpConnection::ConnectionScheme.options - HttpConnection::HttpClientIoUnsupportedOptionNames) + {
                "version": <ConnectionOptionInfo>{
                    "display_name": "JSON-RPC version",
                    "short_desc": "The JSON-RPC protocol version",
                    "type": "string",
                    "desc": "The JSON-RPC protocol version to use (\"1.0\", \"1.1\", or \"2.0\")",
                    "default_value": DefaultJsonRpcVersion,
                },
            },
            "schemes": {
                "jsonrpcios": True,
                "jsonrpcio": True,
            },
            "base_scheme_map": {
                "https": "jsonrpcios",
                "http": "jsonrpcio",
            },
        });
    }

    #! Creates the JsonRpcIoConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes. See below
        @param options connection options

        See \c AbstractConnection::constructor() for \c attributes and \c options reference.
    */
    constructor(string name, string description, string url, hash<auto> attributes = {}, hash<auto> options = {})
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
        - monitor (optional bool): should the connection be monitored? Default: True
        - enabled (optional bool): is the connection enabled? Default: True
        - locked (optional bool): is the connection locked? Default: False
        - debug_data (optional bool): debug data? Default: False
        - tags (optional hash): tags for the connection; no default value

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
    */
    constructor(hash<auto> config, *hash<auto> attr) : HttpBasedConnection(config, attr) {
        real_opts = {"url": real_url} + opts;
    }

    #! returns \c "jsonrpcio"
    string getType() {
        return "jsonrpcio";
    }

    #! returns a @ref JsonRpcClientIo object
    /** @param connect if \c True, the connection is returned ready to use; this parameter is accepted
        for compatibility but connections are established on demand
        @param rtopts this connection type does not accept any runtime options, so this parameter is ignored

        @return a @ref JsonRpcClientIo object
    */
    private JsonRpcClientIo getImpl(bool connect = True, *hash<auto> rtopts) {
        # Convert jsonrpcio/jsonrpcios URL to http/https
        string http_url = real_opts.url;
        if (http_url =~ /^jsonrpcios:/) {
            http_url = regex_subst(http_url, "^jsonrpcios:", "https:");
        } else if (http_url =~ /^jsonrpcio:/) {
            http_url = regex_subst(http_url, "^jsonrpcio:", "http:");
        }

        hash<auto> client_opts = bindEnvReferences(real_opts) - "url";

        return new JsonRpcClientIo(http_url, client_opts);
    }

    #! Returns a JSON-RPC client backed by HttpClientIo
    /** @param connect ignored; connections are established on demand
        @param rtopts this connection type does not accept runtime options

        @return an async-I/O-capable @ref JsonRpcClientIo object
    */
    private JsonRpcClientIo getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return getImpl(connect, rtopts);
    }

    private bool usesConnectOnlyPing() {
        return True;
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

} # namespace JsonRpcClientIo
