# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RedisDataProvider module definition

/** RedisConnection.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the RedisDataProvider module
public namespace RedisDataProvider {
#! class for Redis connections; returns @ref RedisClient objects
/** supports the following runtime options in getImpl():
    - \c "db": overrides the database number at runtime

    @par URL Format
    The URL format for Redis connections is:
    - \c redis://[username:password\@]host[:port][/db]
    - \c rediss://[username:password\@]host[:port][/db] (for TLS connections)

    @par Examples
    - \c redis://localhost - connect to localhost on default port 6379
    - \c redis://localhost:6380 - connect to localhost on port 6380
    - \c redis://secret\@localhost/1 - authenticate with password, select db 1
    - \c redis://user:secret\@localhost/0 - ACL auth with username (Redis 6.0+)
    - \c rediss://localhost - TLS connection to localhost

    The \c ssl_verify_cert connection option sets the verification of the server in TLS connections:
    @ref True "True": the certificate chain and the host name of the server are verified; @ref False "False": the
    server is not verified; if it is not set, the process-wide TLS verification mode applies (see
    @ref Qore::set_global_tls_verify_mode() "set_global_tls_verify_mode()"), which verifies the server by default.
    The option is given to the client only when it is set
    (<a href="https://github.com/qoretechnologies/qore/issues/8744">issue 8744</a>)

    The \c ssl_ca_file and \c ssl_ca_cert_data connection options give the CA certificates that the server is
    verified against instead of the CA certificates of the system: a location of a file in PEM format
    (processed like \c ssl_cert_path of @ref ConnectionProvider::HttpConnection "HttpConnection", also with
    environment variables substituted), and PEM or DER data; an empty value counts as not set, and with both
    options the server is verified against the certificates of both.  The client verifies the server against
    them only, and they turn the verification on unless \c ssl_verify_cert is @ref False "False"; the
    verification of the host name is not changed (qore#8969)
*/
public class RedisConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("RedisDataProvider",
            "RedisConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Redis connection",
            "short_desc": "A connection to a Redis server",
            "desc": "A connection to a Redis server using the `redis` or `rediss` (TLS) protocols",
            "cls": Class::forName("RedisDataProvider::RedisConnection"),
            "schemes": {
                "redis": True,
                "rediss": True,
            },
            "base_scheme_map": {
                "rediss": "redis",
            },
            "options": {
                "connect_timeout": <ConnectionOptionInfo>{
                    "display_name": "Connect timeout",
                    "short_desc": "The connection timeout in seconds",
                    "type": "int",
                    "desc": "The connection timeout in seconds",
                    "default_value": 30,
                },
                "db": <ConnectionOptionInfo>{
                    "display_name": "Database",
                    "short_desc": "The Redis database number to select",
                    "type": "int",
                    "desc": "The Redis database number to select (0-15 by default, configurable per server)",
                    "default_value": 0,
                },
                "max_array_depth": <ConnectionOptionInfo>{
                    "display_name": "Maximum array depth",
                    "short_desc": "Maximum nesting depth for RESP arrays (0 = no limit)",
                    "type": "int",
                    "desc": "Maximum nesting depth for RESP arrays in server responses; 0 disables the limit",
                    "default_value": RedisClient::DefaultMaxArrayDepth,
                },
                "max_array_elements": <ConnectionOptionInfo>{
                    "display_name": "Maximum array elements",
                    "short_desc": "Maximum total elements in a RESP array response (0 = no limit)",
                    "type": "int",
                    "desc": "Maximum total elements decoded in a RESP array response (with pipeline(), counts all "
                        "answers of the pipeline together); 0 disables the limit",
                    "default_value": RedisClient::DefaultMaxArrayElements,
                },
                "max_response_size": <ConnectionOptionInfo>{
                    "display_name": "Maximum response size",
                    "short_desc": "Maximum response size in bytes (0 = no limit)",
                    "type": "int",
                    "desc": "Maximum size in bytes of a Redis response (checked before reading stated bulk lengths "
                        "and while reading lines; with pipeline(), counts all answers of the pipeline together); 0 "
                        "disables the limit",
                    "default_value": RedisClient::DefaultMaxResponseSize,
                },
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "Sets the password for authentication",
                    "type": "string",
                    "desc": "The password for authentication; only used if no password is set in the URL",
                    "sensitive": True,
                },
                # the CA certificates that verify the server, in a file or in the option itself (qore#8969)
                "ssl_ca_cert_data": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_cert_data,
                "ssl_ca_file": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_file,
                # no default value: without it, the process-wide TLS verification mode applies (qore#8744)
                "ssl_verify_cert": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_verify_cert,
                "timeout": <ConnectionOptionInfo>{
                    "display_name": "I/O timeout",
                    "short_desc": "The I/O timeout in seconds",
                    "type": "int",
                    "desc": "The I/O timeout for read and write operations in seconds",
                    "default_value": 30,
                },
                "username": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "Sets the username for ACL authentication",
                    "type": "string",
                    "desc": "The username for ACL authentication (Redis 6.0+); only used if no username is set in "
                        "the URL",
                },
            },
        });
    }

    #! creates the RedisConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes. See below
        @param options connection options
        @param logger optional logger interface for the connection

        See @ref ConnectionProvider::AbstractConnection::constructor() for \c attributes and \c options reference.

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    constructor(string name, string description, string url, hash<auto> attributes = {}, hash<auto> options = {},
            *Logger::LoggerInterface logger)
            : AbstractConnectionWithInfo(name, description, url, attributes, options, logger) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        checkLimitOptions();
    }

    #! creates the RedisConnection object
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
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        checkLimitOptions();
    }

    #! Validates non-negative integer response limit options
    private checkLimitOptions() {
        foreach string opt in (("max_response_size", "max_array_depth", "max_array_elements")) {
            if (exists opts{opt} && opts{opt} < 0) {
                throw "CONNECTION-OPTION-ERROR", sprintf("option %y must be a non-negative integer; got %d",
                    opt, opts{opt});
            }
        }
    }

    #! returns \c "redis"
    string getType() {
        return "redis";
    }

    #! returns runtime options
    /** return a hash with the following keys reflecting support for the corresponding runtime options in getImpl():
        - \c "db": overrides the database number at runtime
    */
    *hash<auto> getRuntimeOptions() {
        return {
            "db": True,
        };
    }

    #! returns a RedisDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a RedisDataProvider object for this connection

        @see hasDataProvider()
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider is created from the connection's members and its constructor options: for restricted code
        # that was lent the connection, from its creator's members, and with options that cannot change the target
        # (qore#7327)
        getLentDataProviderSource(constructor_options);
        return new RedisDataProvider({"redis": get()} + constructor_options);
    }

    #! returns @ref True, as the connection returns a data provider with the \c getDataProvider() method
    /** @return @ref True, as the connection returns a data provider with the \c getDataProvider() method

        @see @ref getDataProvider()
    */
    bool hasDataProvider() {
        return True;
    }

    #! Sets child data provider capabilities
    private setChildCapabilities() {
        children_can_support_apis = True;
    }

    #! Returns a @ref RedisClient object
    /** @param connect if @ref True "True" then a connection is made to the Redis server
        @param rtopts supports the following runtime options:
        - \c "db": overrides the database number at runtime

        @return a RedisClient object
    */
    private RedisClient getImpl(bool connect = True, *hash<auto> rtopts) {
        hash<auto> client_opts = getClientOptions(rtopts);
        # the client connects only when asked: its constructor connects unless no_connect is set (qore#8107)
        client_opts.no_connect = True;
        RedisClient client(client_opts);
        if (connect) {
            client.connect();
        }
        return client;
    }

    #! Returns the options for creating a RedisClient
    private hash<auto> getClientOptions(*hash<auto> rtopts) {
        hash<auto> client_opts = <auto>{
            "host": urlh.host ?? "localhost",
        };

        if (urlh.port) {
            client_opts.port = urlh.port;
        }

        # Handle username - URL takes precedence, then options
        if (urlh.username) {
            client_opts.username = decode_url_userinfo(urlh.username, False, "REDIS-URL-ERROR");
        } else if (opts.username) {
            client_opts.username = opts.username;
        }

        # Handle password - URL takes precedence, then options
        if (urlh.password) {
            client_opts.password = decode_url_userinfo(urlh.password, True, "REDIS-URL-ERROR");
        } else if (opts.password) {
            client_opts.password = opts.password;
        }

        # Handle database - runtime options take precedence, then URL path, then options
        if (exists rtopts.db) {
            client_opts.db = rtopts.db;
        } else if (urlh.path && urlh.path != "/") {
            string path = urlh.path;
            if (path[0] == "/") {
                path = path.substr(1);
            }
            if (path.val()) {
                client_opts.db = path.toInt();
            }
        } else if (exists opts.db) {
            client_opts.db = opts.db;
        }

        # TLS based on protocol
        if (urlh.protocol == "rediss") {
            client_opts.tls = True;
        }
        # only when set: without it, the process-wide TLS verification mode applies (qore#8744)
        if (exists opts.ssl_verify_cert) {
            client_opts.ssl_verify_cert = opts.ssl_verify_cert;
        }
        # the CA certificates that verify the server (qore#8969)
        client_opts += bindEnvReferences(opts){ConnectionProvider::HttpConnection::ProtocolTrustOptionNames};

        # Timeouts from options
        if (opts.connect_timeout) {
            client_opts.connect_timeout = seconds(opts.connect_timeout);
        }
        if (opts.timeout) {
            client_opts.timeout = seconds(opts.timeout);
        }
        if (exists opts.max_response_size) {
            client_opts.max_response_size = opts.max_response_size;
        }
        if (exists opts.max_array_depth) {
            client_opts.max_array_depth = opts.max_array_depth;
        }
        if (exists opts.max_array_elements) {
            client_opts.max_array_elements = opts.max_array_elements;
        }

        return client_opts;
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
}
