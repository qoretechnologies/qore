# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MemcachedConnection class definition

/** MemcachedConnection.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

public namespace MemcachedDataProvider {
#! Memcached connection class
/** Provides connection support for memcached servers using the memcached:// and memcacheds:// URL schemes.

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
public class MemcachedConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    public {
        #! Connection scheme information
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("MemcachedDataProvider",
            "MemcachedConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Memcached connection",
            "short_desc": "Connection to a memcached server",
            "desc": "Connection to a memcached server for caching data using the memcached binary protocol",
            "cls": Class::forName("MemcachedDataProvider::MemcachedConnection"),
            "schemes": {
                "memcached": True,
                "memcacheds": True,
            },
            "base_scheme_map": {
                "tcp": "memcached",
                "tls": "memcacheds",
                "ssl": "memcacheds",
            },
            "options": ConnectionOptions,
        });

        #! Connection options
        const ConnectionOptions = {
            "connect_timeout": <ConnectionOptionInfo>{
                "display_name": "Connect timeout",
                "short_desc": "Connection timeout in milliseconds",
                "type": "timeout",
                "desc": "Connection timeout in milliseconds (default: 30000)",
                "default_value": 30000,
            },
            "io_timeout": <ConnectionOptionInfo>{
                "display_name": "I/O timeout",
                "short_desc": "Read/write timeout in milliseconds",
                "type": "timeout",
                "desc": "I/O timeout in milliseconds for read/write operations (default: 15000)",
                "default_value": 15000,
            },
            "max_response_size": <ConnectionOptionInfo>{
                "display_name": "Maximum response size",
                "short_desc": "Maximum response body size in bytes (0 = no limit)",
                "type": "int",
                "desc": "Maximum size in bytes of a Memcached response body (and cumulative multi-get/stats total); "
                    "0 disables the limit",
                "default_value": MemcachedClient::DefaultMaxResponseSize,
            },
            # the CA certificates that verify the server, in a file or in the option itself (qore#8969)
            "ssl_ca_cert_data": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_cert_data,
            "ssl_ca_file": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_file,
            # no default value: without it, the process-wide TLS verification mode applies (qore#8744)
            "ssl_verify_cert": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_verify_cert,
        };
    }

    #! Creates the connection object from a URL
    /** @param name the name of the connection
        @param desc a description of the connection
        @param url the URL to connect to
        @param attributes connection attributes
        @param options connection options
    */
    constructor(string name, string desc, string url, hash<auto> attributes = {}, hash<auto> options = {})
            : AbstractConnectionWithInfo(name, desc, url, attributes, options) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        checkLimitOptions();
    }

    #! Creates the connection object from a hash
    /** @param config a hash with connection configuration
        @param attr optional connection attributes
    */
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
        checkLimitOptions();
    }

    #! Validates non-negative integer response limit options
    private checkLimitOptions() {
        if (exists opts.max_response_size && opts.max_response_size < 0) {
            throw "CONNECTION-OPTION-ERROR", sprintf("option \"max_response_size\" must be a non-negative integer; "
                "got %d", opts.max_response_size);
        }
    }

    #! Returns the connection type
    string getType() {
        return "memcached";
    }

    #! Returns True if the connection supports the data provider API
    bool hasDataProvider() {
        return True;
    }

    #! Returns a data provider for this connection
    /** @param constructor_options optional constructor options for the data provider
        @return a MemcachedDataProvider object
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider is created from the connection's members and its constructor options: for restricted code
        # that was lent the connection, from its creator's members, and with options that cannot change the target
        # (qore#7327)
        getLentDataProviderSource(constructor_options);
        return new MemcachedDataProvider({"memcached": get()} + constructor_options);
    }

    #! Returns the connection object
    /** @param connect if True, connects to the server
        @param rtopts runtime options
        @return a MemcachedClient object
    */
    private MemcachedClient getImpl(bool connect = True, *hash<auto> rtopts) {
        MemcachedClient client(getConnectionOptions() + rtopts);
        if (connect) {
            client.connect();
        }
        return client;
    }

    #! Returns connection options for the client
    private hash<auto> getConnectionOptions() {
        return {
            "url": url,
        } + bindEnvReferences(opts);
    }

    #! Returns the ConnectionSchemeInfo hash
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns @ref True "True": the clients replace the environment variable references in the file locations
    private bool keepsEnvReferences() {
        return True;
    }
}
}
