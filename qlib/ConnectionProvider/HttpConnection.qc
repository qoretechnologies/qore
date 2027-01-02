# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore HttpConnection class definition

/*  HttpConnection.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! The ConnectionProvider namespace
/** All public declarations in the %ConnectionProvider module are defined in this namespace
*/
public namespace ConnectionProvider {
#! class for HTTP connections; returns @ref Qore::HTTPClient objects
/** Supports the following options:
    - \c "assume_encoding": assumes the given encoding if the server does not send a charset value
    - \c "connect_timeout": connection timeout to use in milliseconds (default: 45 seconds)
    - \c "error_passthru": if @ref True "True" then HTTP status codes indicating errors will not cause an
      \c HTTP-CLIENT-RECEIVE-ERROR exception to be raised, rather such responses will be passed through to the
      caller like any other response
    - \c "headers": headers to add in each outgoing request
    - \c "http_version": HTTP version to use (\c "auto", \c "1.0", \c "1.1", \c "2.0", or \c "3.0", defaults to
      \c "auto"); HTTP/2 (\c "2.0" or \c "auto") requires TLS and is negotiated via ALPN; HTTP/3 (\c "3.0")
      requires TLS and uses QUIC as the transport protocol
    - \c "max_redirects": maximum redirects to support
    - \c "max_response_body_size": the maximum size in bytes of a response body received into memory, as received
      and after its content encoding is decoded (0, the default, means no limit)
    - \c "negotiate_auth": enables Kerberos/SPNEGO HTTP Negotiate authentication for REST clients that support it
    - \c "negotiate_credential_cache": credential cache to use for Kerberos/SPNEGO HTTP Negotiate authentication
    - \c "negotiate_delegation_mode": delegation mode for Kerberos/SPNEGO HTTP Negotiate authentication
    - \c "negotiate_keytab": client keytab to use for Kerberos/SPNEGO HTTP Negotiate authentication
    - \c "negotiate_preemptive": if \c True, send the initial Negotiate token before receiving a 401 challenge
    - \c "negotiate_service_principal": Kerberos service principal to use; if omitted, REST clients derive a
      host-based \c HTTP service name from the URL
    - \c "password": The password for authentication; only used if no username or password is set in the URL and if
      the \c username option is also used
    - \c "pre_encoded_urls": If @ref True "True" then all URI paths in URLs are assumed to be already
      <a href="https://en.wikipedia.org/wiki/Percent-encoding">percent encoded</a>; if this flag is set and any
      unencoded characters are sent in a URL with a new request, an exception is raised
    - \c "proxy": proxy URL to use; the option is sensitive: a proxy URL can carry credentials, so it is not shown in the
      information and ping results of the connection without passwords
    - \c "redirect_passthru": if @ref True "True" then redirect responses will be passed to the caller instead of
      processed
    - \c "sensitive_headers": a list of names of further headers carrying credentials, matched without regard to
      case; stripped on cross-origin redirects and redacted in connection information and diagnostics like the
      headers that carry credentials by their names (see @ref Qore::HTTPClient::isCredentialHeader()
      "HTTPClient::isCredentialHeader()"); a name that is not a non-empty string or that contains a control character
      is rejected when the connection is created
    - \c "ssl_ca_cert_data": CA certificates in PEM format (string) or one CA certificate in DER format (binary) that
      the server's certificate is verified against instead of the default CA certificates of the system; they are
      turned into an @ref Qore::SSLTrustStore "SSLTrustStore" for the client.  An empty value counts as not set; the
      data is checked when the connection is created (data that holds no certificate, a private key or a malformed
      certificate is refused with \c CONNECTION-OPTION-ERROR), and it cannot be combined with \c "ssl_ca_path" or
      \c "ssl_trust_store", which it would replace; with \c "ssl_ca_file", the server is verified against the
      certificates of both (since %ConnectionProvider 3.5)
    - \c "ssl_ca_file": a location of a file with the CA certificates in PEM format that the server's certificate is
      verified against instead of the default CA certificates of the system; processed like \c "ssl_cert_path": the
      location is a path or a location of any scheme registered with the \c FileLocationHandler module, and
      environment variables in it are substituted; an empty value counts as not set (since %ConnectionProvider 3.2);
      a file that holds a private key, no certificate in PEM format or a malformed certificate, or that is larger
      than 8 MiB, is refused with \c CONNECTION-OPTION-ERROR naming the option, but neither the location nor the
      content: a file at a path when the connection is created, by every connection that takes this option, and a
      location with a scheme when its client is created (since %ConnectionProvider 3.10)
    - \c "ssl_ca_path": a directory with CA certificates in PEM format named by the hash of their subject names that
      the server's certificate is verified against instead of the default CA certificates of the system (since
      %ConnectionProvider 3.2)
    - \c "ssl_cert_path": a path to an X.509 client certificate file in PEM format
    - \c "ssl_key_path": a path to a private key file in PEM format for the X.509 client certificate
    - \c "ssl_key_password": the password to the private key given with \c "ssl_key_path"
    - \c "ssl_pinned_cert": the certificate pinned for the server, in PEM format (string) or DER format (binary): the
      server is accepted if and only if its certificate is this certificate (the same DER bytes), without verifying
      the certificate chain and the host name; the pin takes precedence over \c "ssl_verify_cert" and the
      process-wide TLS verification mode, and a value that is not a certificate is refused when a client is created
      (since %ConnectionProvider 3.1; see @ref Qore::HTTPClient::constructor(hash<auto>) "HTTPClient::constructor()")
    - \c "ssl_trust_store": an @ref Qore::SSLTrustStore "SSLTrustStore" object that the server's certificate is
      verified against instead of \c "ssl_ca_file", \c "ssl_ca_path" and the default CA certificates of the system;
      it implies \c "ssl_verify_cert" unless that option is @ref False "False" (since %ConnectionProvider 3.2)
    - \c "ssl_verify_cert": if @ref True "True" then the server's certificate and host name will be verified; if
      @ref False "False", the server will not be verified; if not set, the process-wide TLS verification mode applies
      (see set_global_tls_verify_mode()), which verifies the server by default; the \c ssl_verify_cert option of a
      \c conn:// file location cannot set another verification than the connection's
      (<a href="https://github.com/qoretechnologies/qore/issues/8893">issue 8893</a>)
    - \c "timeout": transfer timeout to use in milliseconds (default: 45 seconds)
    - \c "username": The username for HTTP basic authentication; only used if no username or password is set in the
      URL and if the \c password option is also used

    @see @ref Qore::HTTPClient::constructor(hash<auto>) "HTTPClient::constructor(hash<auto> opts)" for more
    information on the above options

    @note The raw @ref Qore::HTTPClient "HTTPClient" object returned by this connection does not implement the
    SPNEGO retry exchange. If \c negotiate_auth is enabled, raw \c HttpConnection paths such as \c get(),
    \c startPollConnect(), and \c startPollRequest() raise \c HTTP-NEGOTIATE-AUTH-ERROR. Use
    \c RestConnection, \c RestClient, or \c RestClientIo for Kerberos/SPNEGO HTTP Negotiate authentication.

    @note The options of a \c conn:// file location of this connection cannot change the connection's
    \c max_response_body_size, \c proxy, \c ssl_cert_data, \c ssl_cert_path, \c ssl_key_data, \c ssl_key_password,
    \c ssl_key_path, \c ssl_pinned_cert or \c ssl_verify_cert option (see @ref HttpFileLocationFixedOptions): such a
    location option is accepted only if it repeats the connection's value, or if it gives no value where the
    connection has none, and the secret options \c proxy, \c ssl_cert_path, \c ssl_key_data, \c ssl_key_password
    and \c ssl_key_path (see @ref HttpFileLocationSecretOptions) cannot be given with any value; otherwise the
    location raises \c LOCATION-ERROR.  The path of such a location cannot change the target host, port or
    credentials of the connection (<a href="https://github.com/qoretechnologies/qore/issues/8931">issue 8931</a>)
*/
public class HttpConnection inherits AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    public {
        #! HTTP Negotiate delegation modes
        const list<hash<AllowedValueInfo>> NegotiateDelegationModeAllowedValues = (
            <AllowedValueInfo>{
                "value": "none",
                "desc": "Do not delegate credentials",
            },
            <AllowedValueInfo>{
                "value": "s4u",
                "desc": "Use constrained delegation with S4U where supported",
            },
            <AllowedValueInfo>{
                "value": "direct",
                "desc": "Delegate the initiator credential directly where supported",
            },
        );

        #! HTTP Negotiate option names
        const list<string> NegotiateOptionNames = (
            "negotiate_auth",
            "negotiate_service_principal",
            "negotiate_keytab",
            "negotiate_credential_cache",
            "negotiate_preemptive",
            "negotiate_delegation_mode",
        );

        #! HTTPConnection option names not supported by HttpClientIo-backed protocol clients (qore#9749)
        /** @since ConnectionProvider 3.16 */
        const list<string> HttpClientIoUnsupportedOptionNames = NegotiateOptionNames + (
            "encode_chars",
            "error_passthru",
            "pre_encoded_urls",
        );

        #! HTTPConnection options supported by HttpClientIo-backed protocol connections (qore#9749)
        /** @since ConnectionProvider 3.16 */
        const hash<string, hash<ConnectionOptionInfo>> HttpClientIoConnectionOptions =
            ConnectionScheme.options - HttpClientIoUnsupportedOptionNames;

        #! The names of the options that give the CA certificates and the trust store that verify the server
        /** Connection types that reuse the options of this one with a client that does not take them leave them
            out (qore#9124)

            @since ConnectionProvider 3.2
        */
        const list<string> TrustOptionNames = (
            "ssl_ca_cert_data",
            "ssl_ca_file",
            "ssl_ca_path",
            "ssl_trust_store",
        );

        #! The names of the CA certificate options that the protocol connection schemes take (qore#8969)
        /** The connection schemes of the protocol clients (\c imap, \c pop3, \c smtp, \c redis, \c memcached,
            \c mllp and others that take \c ssl_verify_cert) take these two options of this connection type, and no
            other trust option: the CA certificates of the server in a file (\c ssl_ca_file) or in the option
            itself (\c ssl_ca_cert_data); the client verifies the server against them only, and a connection scheme
            whose client cannot take them leaves them out

            @since ConnectionProvider 3.5
        */
        const list<string> ProtocolTrustOptionNames = (
            "ssl_ca_cert_data",
            "ssl_ca_file",
        );

        #! HTTP Negotiate option metadata
        const hash<string, hash<ConnectionOptionInfo>> NegotiateOptions = {
            "negotiate_auth": <ConnectionOptionInfo>{
                "display_name": "Kerberos Negotiate auth?",
                "short_desc": "Enables Kerberos/SPNEGO HTTP Negotiate authentication",
                "type": "bool",
                "desc": "Enables Kerberos/SPNEGO HTTP Negotiate authentication for REST clients that support it; "
                    "raw HTTPClient paths reject this option with HTTP-NEGOTIATE-AUTH-ERROR",
                "default_value": False,
            },
            "negotiate_service_principal": <ConnectionOptionInfo>{
                "display_name": "Kerberos service principal",
                "short_desc": "The Kerberos HTTP service principal",
                "type": "string",
                "desc": "The Kerberos service principal to use for HTTP Negotiate authentication; if omitted, "
                    "REST clients derive a host-based HTTP service name from the URL",
            },
            "negotiate_keytab": <ConnectionOptionInfo>{
                "display_name": "Kerberos client keytab",
                "short_desc": "Client keytab for Kerberos HTTP Negotiate authentication",
                "type": "string",
                "desc": "Client keytab to use for Kerberos/SPNEGO HTTP Negotiate authentication",
                "subst_env_vars": True,
                "keep_env_refs": True,
            },
            "negotiate_credential_cache": <ConnectionOptionInfo>{
                "display_name": "Kerberos credential cache",
                "short_desc": "Credential cache for Kerberos HTTP Negotiate authentication",
                "type": "string",
                "desc": "Credential cache to use for Kerberos/SPNEGO HTTP Negotiate authentication",
                "subst_env_vars": True,
                "keep_env_refs": True,
            },
            "negotiate_preemptive": <ConnectionOptionInfo>{
                "display_name": "Preemptive Kerberos Negotiate?",
                "short_desc": "Sends the initial Negotiate token without waiting for a 401 challenge",
                "type": "bool",
                "desc": "If True, send the initial Negotiate token before receiving a 401 challenge",
                "default_value": False,
            },
            "negotiate_delegation_mode": <ConnectionOptionInfo>{
                "display_name": "Kerberos delegation mode",
                "short_desc": "Delegation mode for Kerberos HTTP Negotiate authentication",
                "type": "string",
                "desc": "Delegation mode for Kerberos/SPNEGO HTTP Negotiate authentication",
                "default_value": "none",
                "allowed_values": NegotiateDelegationModeAllowedValues,
            },
        };

        #! Connection options understood by the \c FileLocationHandler HTTP location handler
        /** Forwarded by @ref getFileLocationRedirect() so that \c "conn://" locations resolved through this
            connection honor the TLS settings, timeouts, response body size limit, and proxy configured on the
            connection

            @since ConnectionProvider 3.1
        */
        const HttpFileLocationOptions = (
            "connect_timeout",
            "max_response_body_size",
            "proxy",
            "ssl_cert_data",
            "ssl_cert_path",
            "ssl_key_data",
            "ssl_key_password",
            "ssl_key_path",
            "ssl_pinned_cert",
            "ssl_verify_cert",
            "timeout",
        );

        #! Connection options that the options of a \c "conn://" location cannot change
        /** These options decide the server or proxy that the connection's requests and credentials go to, the
            identity that the client presents, how the server is authenticated, and how much of a response is
            received into memory; @ref getFileLocationRedirect() returns them as the \c fixed_opts of its redirect,
            so a location option with one of these names is accepted only if it repeats the connection's value (or
            gives no value where the connection has none); a location cannot give the options of
            @ref HttpFileLocationSecretOptions at all

            @since ConnectionProvider 3.1
        */
        const list<string> HttpFileLocationFixedOptions = (
            "max_response_body_size",
            "proxy",
            "ssl_cert_data",
            "ssl_cert_path",
            "ssl_key_data",
            "ssl_key_password",
            "ssl_key_path",
            "ssl_pinned_cert",
            "ssl_verify_cert",
        );

        #! Options of @ref HttpFileLocationFixedOptions whose value is secret
        /** A proxy URL can carry credentials, the private key and its password are secret, and the paths of the
            client certificate and key name local files that a location must not be able to confirm by a guess;
            @ref getFileLocationRedirect() returns these options as the \c secret_opts of its redirect, so a
            \c "conn://" location cannot give them with any value, not even the connection's own

            @since ConnectionProvider 3.1
        */
        const list<string> HttpFileLocationSecretOptions = (
            "proxy",
            "ssl_cert_path",
            "ssl_key_data",
            "ssl_key_password",
            "ssl_key_path",
        );

        #! Connection entry info
        const hash<ConnectionSchemeInfo> ConnectionScheme = ConnectionProvider::connection_scheme_presentation("ConnectionProvider",
            "HttpConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "HTTP connection",
            "short_desc": "A connection to a HTTP server",
            "desc": "A connectioas to a HTTP server",
            "cls": Class::forName("HttpConnection"),
            "schemes": {
                "https": True,
                "http": True,
            },
            "options": NegotiateOptions + {
                "assume_encoding": <ConnectionOptionInfo>{
                    "display_name": "Assume character encoding",
                    "short_desc": "Sets the character encoding to assume if 'charset' is missing",
                    "type": "string",
                    "desc": "Assumes the given encoding if the server does not send a `charset` value",
                },
                "connect_timeout": <ConnectionOptionInfo>{
                    "display_name": "Connect timeout",
                    "short_desc": "The connect timeout in milliseconds",
                    "type": "timeout",
                    "desc": "The connection timeout to use in milliseconds (default: 45 seconds)",
                    "default_value": 45000,
                },
                "disable_automatic_pings": <ConnectionOptionInfo>{
                    "display_name": "Disable automatic pings?",
                    "short_desc": "Disables automatic pings",
                    "type": "bool",
                    "desc": "Disables automatic pings; useful for rate-limited or metered connections",
                },
                "encode_chars": <ConnectionOptionInfo>{
                    "display_name": "Encode URL characters",
                    "short_desc": "A set of additional characters to subject to percent encoding in URLs",
                    "type": "string",
                    "desc": "A set of additional characters to subject to percent encoding in URLs",
                },
                "error_passthru": <ConnectionOptionInfo>{
                    "display_name": "Error passthrough",
                    "short_desc": "If errors should be returned like normal successful responses",
                    "type": "bool",
                    "desc": "If `True` then HTTP status codes indicating errors will not cause an "
                        "`HTTP-CLIENT-RECEIVE-ERROR` exception to be raised, rather such responses will be "
                        "passed through to the caller like any other response",
                    "default_value": False,
                },
                "headers": <ConnectionOptionInfo>{
                    "display_name": "HTTP headers",
                    "short_desc": "Sets HTTP headers to include in each request",
                    "type": "hash",
                    "desc": "Sets HTTP headers to include in each outgoing request",
                    "sensitive_entries": SensitiveOptionEntries::NamedHttpHeaderEntries,
                },
                "ping_method": <ConnectionOptionInfo>{
                    "display_name": "Ping method",
                    "short_desc": "The HTTP method to use for pings",
                    "type": "string",
                    "desc": "The HTTP method to use for an advanced ping; this and `ping_path` must be set to make "
                        "an HTTP request as a part of the socket polling ping operation; must be a valid HTTP method "
                        "name",
                },
                "ping_path": <ConnectionOptionInfo>{
                    "display_name": "Ping path",
                    "short_desc": "The URI path to use for pings",
                    "type": "string",
                    "desc": "The URI path to use for an advanced ping; this and `ping_method` must be set to make "
                        "an HTTP request as a part of the socket polling ping operation.  If the value for this "
                        "option begins with a `/` character, then it replaces any connection path for the HTTP "
                        "client, otherwise the value is appended to the connection path for the HTTP client.",
                },
                "ping_headers": <ConnectionOptionInfo>{
                    "display_name": "Ping headers",
                    "short_desc": "Any HTTP headers to send with pings",
                    "type": "hash",
                    "desc": "Any HTTP headers to send when performing an advanced ping operation; ignored if either "
                        "one of `ping_method` and `ping_path` are not set",
                    "sensitive_entries": SensitiveOptionEntries::NamedHttpHeaderEntries,
                },
                "ping_body": <ConnectionOptionInfo>{
                    "display_name": "Ping body",
                    "short_desc": "The message body to send with pings",
                    "type": "auto",
                    "desc": "Any message body to send when performing an advanced ping operation; ignored if either "
                        "one of `ping_method` and `ping_path` are not set or if `ping_method` is `GET`",
                },
                "http_version": <ConnectionOptionInfo>{
                    "display_name": "HTTP version",
                    "short_desc": "The HTTP version to use",
                    "type": "string",
                    "desc": "The HTTP version to use: `auto` (HTTP/3-first happy eyeballs for HTTPS, default), "
                        "`1.0`, `1.1`, `2.0`, or `3.0`. HTTP/2 requires TLS and is negotiated via ALPN. HTTP/3 requires "
                        "TLS and uses QUIC as the transport protocol",
                    "default_value": "auto",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "auto",
                            "desc": "Use HTTP/3-first happy eyeballs for HTTPS; fall back to HTTP/2 if needed (default)",
                        },
                        <AllowedValueInfo>{
                            "value": "1.0",
                            "desc": "HTTP/1.0 only",
                        },
                        <AllowedValueInfo>{
                            "value": "1.1",
                            "desc": "HTTP/1.1 only",
                        },
                        <AllowedValueInfo>{
                            "value": "2.0",
                            "desc": "Require HTTP/2, fail if the server doesn't support it (TLS required)",
                        },
                        <AllowedValueInfo>{
                            "value": "3.0",
                            "desc": "Require HTTP/3 (QUIC), fail if unavailable (TLS required)",
                        },
                    ),
                },
                "max_redirects": <ConnectionOptionInfo>{
                    "display_name": "Max redirects",
                    "short_desc": "Sets the maximum HTTP redirects to support",
                    "type": "int",
                    "desc": "Sets the maximum HTTP redirects to support in a single request",
                },
                "max_response_body_size": <ConnectionOptionInfo>{
                    "display_name": "Max response body size",
                    "short_desc": "The maximum size of a response body received into memory",
                    "type": "int",
                    "desc": "The maximum size in bytes of a response body that is received into memory, as "
                        "received and after its content encoding (such as `gzip`) is decoded; `0` (the default) "
                        "means no limit.\n\n"
                        "A larger response fails the request, so a huge response, or a small compressed response "
                        "that expands to a huge size, cannot exhaust memory.",
                },
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "The password for HTTP basic authentication",
                    "type": "string",
                    "desc": "The password for HTTP basic authentication; only used if no username or password is set "
                        "in the URL and if the `username` option is also used",
                    "sensitive": True,
                },
                "pre_encoded_urls": <ConnectionOptionInfo>{
                    "display_name": "Pre-encoded URLs",
                    "short_desc": "If true then URLs are assumed to be preencoded",
                    "type": "bool",
                    "desc": "If `true` then all URI paths in URLs are assumed to be already "
                        "[percent encoded](https://en.wikipedia.org/wiki/Percent-encoding); if this flag is set and "
                        "any unencoded characters are sent in a URL with a new request, an exception is raised",
                },
                "proxy": <ConnectionOptionInfo>{
                    "display_name": "HTTP proxy",
                    "short_desc": "The HTTP proxy to use",
                    "type": "string",
                    "desc": "The HTTP proxy URL to use; it can carry a user name and a password, so the option is "
                        "not shown in the information of the connection without passwords",
                    "sensitive": True,
                },
                "redirect_passthru": <ConnectionOptionInfo>{
                    "display_name": "Redirect passthrough",
                    "short_desc": "If true then redirect responses are returned to the caller",
                    "type": "bool",
                    "desc": "If `True` then redirect responses will be passed to the caller instead of processed",
                    "default_value": False,
                },
                "sensitive_headers": <ConnectionOptionInfo>{
                    "display_name": "Sensitive headers",
                    "short_desc": "Additional credential-bearing header names",
                    "type": "softlist",
                    "desc": "A list of names of further headers carrying credentials, matched without regard to "
                        "case; stripped on cross-origin redirects and redacted in connection information and "
                        "diagnostics like `Authorization`, `Cookie` and the headers whose names contain `token`, "
                        "`secret`, `api-key`, `apikey`, `password` or `auth`",
                },
                "ssl_ca_cert_data": <ConnectionOptionInfo>{
                    "display_name": "CA certificate data",
                    "short_desc": "CA certificate data that the server is verified against",
                    "type": "data",
                    "desc": "One or more CA certificates in PEM format (string), or one CA certificate in DER format "
                        "(binary); if set, the server's certificate is verified against these CA certificates "
                        "instead of the default CA certificates of the system; with `ssl_ca_file`, against the "
                        "certificates of both; it cannot be combined with `ssl_ca_path` or `ssl_trust_store`; an "
                        "empty value counts as not set",
                },
                "ssl_ca_file": <ConnectionOptionInfo>{
                    "display_name": "CA certificate file",
                    "short_desc": "A file with the CA certificates that the server is verified against",
                    "type": "file-as-string",
                    "desc": "The location of a file with one or more CA certificates in PEM format; if set, the "
                        "server's certificate is verified against these CA certificates instead of the default CA "
                        "certificates of the system; processed with `FileLocationHandler`, so it may be a bare path "
                        "or any registered scheme (`file://`, `http(s)://`, `sftp://`, ...); an empty value counts "
                        "as not set",
                    "subst_env_vars": True,
                    "keep_env_refs": True,
                    "freeform": True,
                },
                "ssl_ca_path": <ConnectionOptionInfo>{
                    "display_name": "CA certificate directory",
                    "short_desc": "A directory with the CA certificates that the server is verified against",
                    "type": "string",
                    "desc": "The path of a directory with CA certificates in PEM format named by the hash of their "
                        "subject names; if set, the server's certificate is verified against these CA certificates "
                        "instead of the default CA certificates of the system",
                    "subst_env_vars": True,
                    "keep_env_refs": True,
                },
                "ssl_cert_data": <ConnectionOptionInfo>{
                    "display_name": "SSL certificate data",
                    "short_desc": "X.509 certificate data",
                    "type": "data",
                    "desc": "The X.509 certificate data in PEM format (string) or in DER format (binary); if this "
                        "option is set, then `ssl_cert_path` is ignored",
                },
                "ssl_cert_path": <ConnectionOptionInfo>{
                    "display_name": "SSL certificate location",
                    "short_desc": "The location of the X.509 client certificate to use",
                    "type": "file-as-string",
                    "desc": "The location of a X.509 client certificate file in PEM format; "
                        "processed with `FileLocationHandler`, so it may be a bare path or "
                        "any registered scheme (`file://`, `http(s)://`, `sftp://`, ...)",
                    "subst_env_vars": True,
                    "keep_env_refs": True,
                    "freeform": True,
                },
                "ssl_key_password": <ConnectionOptionInfo>{
                    "display_name": "SSL key password",
                    "short_desc": "The password to the private key",
                    "type": "string",
                    "desc": "The password to the private key given with `ssl_key_path`",
                    "sensitive": True,
                },
                "ssl_key_data": <ConnectionOptionInfo>{
                    "display_name": "SSL key data",
                    "short_desc": "X.509 private key data",
                    "type": "data",
                    "desc": "The X.509 private key data in PEM format (string) or in DER format (binary); if this "
                        "option is set, then `ssl_key_path` is ignored",
                    "sensitive": True,
                },
                "ssl_key_path": <ConnectionOptionInfo>{
                    "display_name": "SSL key location",
                    "short_desc": "The location of the private key file",
                    "type": "file-as-string",
                    "desc": "The location of a private key file in PEM format for the X.509 "
                        "client certificate; processed with `FileLocationHandler`, so it may "
                        "be a bare path or any registered scheme (`file://`, `http(s)://`, "
                        "`sftp://`, ...)",
                    "subst_env_vars": True,
                    "keep_env_refs": True,
                    "freeform": True,
                },
                "ssl_pinned_cert": <ConnectionOptionInfo>{
                    "display_name": "Pinned server certificate",
                    "short_desc": "The certificate pinned for the server",
                    "type": "data",
                    "desc": "The X.509 certificate pinned for the server in PEM format (string) or in DER format "
                        "(binary); if set, the server is accepted if and only if its certificate is this "
                        "certificate, without verifying the certificate chain and the host name; the pin takes "
                        "precedence over `ssl_verify_cert`",
                },
                "ssl_trust_store": <ConnectionOptionInfo>{
                    "display_name": "Trust store",
                    "short_desc": "An in-memory trust store that the server is verified against",
                    "type": "object",
                    "desc": "An `SSLTrustStore` object: the server's certificate is verified against its CA "
                        "certificates instead of the CA certificate files and the default CA certificates of the "
                        "system; it implies `ssl_verify_cert` unless that option is `False`",
                },
                "ssl_verify_cert": <ConnectionOptionInfo>{
                    "display_name": "SSL verify certificate",
                    "short_desc": "If true then server certificates will be verified",
                    "type": "bool",
                    # the connection schemes of the protocol clients reuse this option (qore#8744)
                    "desc": "If `True`, the certificate chain and the host name of the server are verified; if "
                        "`False`, the server is not verified; if not set, the process-wide TLS verification mode "
                        "applies, which verifies the server by default",
                },
                "timeout": <ConnectionOptionInfo>{
                    "display_name": "I/O timeout",
                    "short_desc": "The maximum time an individual I/O operation can take in milliseconds",
                    "type": "timeout",
                    "desc": "The transfer timeout to use in milliseconds (default: 45 seconds)",
                    "default_value": 45000,
                },
                "username": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "Sets the username for HTTP basic authentication",
                    "type": "string",
                    "desc": "The username for authentication; only used if no username or password is set in the URL "
                        "and if the `password` option is also used",
                },
            },
        });

        #! HttpConnection object connection options
        const hash<string, bool> Options = map {$1: True}, keys ConnectionScheme.options;

        #! Connection options passed as request options to the data provider returned by getDataProvider()
        /** @since ConnectionProvider 3.1
        */
        const list<string> DataProviderRequestOptions = (
            "assume_encoding",
            "error_passthru",
            "headers",
            "pre_encoded_urls",
        );

        #! Maps HTTPClient HTTP version options to HttpClientIo protocol modes
        /** HttpClientIo implements HTTP/1.1 for both legacy HTTP/1.x selections.

            @since ConnectionProvider 3.1
        */
        const hash<string, string> AsyncHttpVersionMap = {
            "auto": "auto",
            "1.0": "h1",
            "1.1": "h1",
            "2.0": "h2",
            "3.0": "h3",
        };
    }

    #! Creates the HttpConnection object
    /** @param name the name of the connection
        @param desc connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes. See below
        @param options connection options
        @param logger optional logger interface for the connection

        See @ref ConnectionProvider::AbstractConnection::constructor() for \c attributes and \c options reference.

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    constructor(string name, string desc, string url, hash<auto> attributes = {}, hash<auto> options = {},
            *LoggerInterface logger)
            : AbstractConnectionWithInfo(name, desc, url, attributes, options, logger) {
        # a CA file that holds a private key or no PEM certificate is refused here (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! Creates the HttpConnection object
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
        # a CA file that holds a private key or no PEM certificate is refused here (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! Returns \c "http"
    string getType() {
        return "http";
    }

    #! Returns an HttpClientDataProvider object for this connection
    /** The data provider makes its requests with the connection manager returned by \c getAsync() and this
        connection's URL; the \c headers, \c error_passthru, \c pre_encoded_urls, and \c assume_encoding options and
        the \c username and \c password options are used as its request options.

        @param constructor_options request options for the data provider, overriding the connection's options;
        the headers given are merged with the connection's headers; see the
        @ref httpclientdataproviderintro "HttpClientDataProvider" module for the supported
        options

        @return an \c HttpClientDataProvider::HttpClientDataProvider object for this connection

        @throw CONSTRUCTOR-ERROR an unsupported option was given in \a constructor_options
        @throw HTTP-NEGOTIATE-AUTH-ERROR the \c negotiate_auth option is set; the data provider does not support
        Kerberos/SPNEGO authentication

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection: the data provider makes its requests with the connection's async client (see
        AbstractConnection::checkCallerClientDomains(); qore#6954)

        @note Before %ConnectionProvider 3.1, this method loaded a nonexistent \c HttpDataProvider module and always
        failed

        @see hasDataProvider()
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the module's code creates the data provider's client only for code that may use the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        # to avoid circular dependencies, this object loads the HttpClientDataProvider module and creates the data
        # provider object dynamically
        # for restricted code that was lent the connection: its creator's file path options, and no data provider
        # options that name files (qore#7327)
        AbstractConnection src = getLentDataProviderSource(constructor_options);
        load_module("HttpClientDataProvider");
        hash<auto> req_opts = (map {$1: src.opts{$1}}, DataProviderRequestOptions, exists src.opts{$1}) ?? {};
        if (src.opts.username.val() && src.opts.password.val()
                && (!src.urlh.username.val() || !src.urlh.password.val())) {
            req_opts.username = src.opts.username;
            req_opts.password = src.opts.password;
        }
        if (constructor_options.headers) {
            req_opts.headers = (req_opts.headers ?? {}) + constructor_options.headers;
        }
        req_opts += constructor_options - "headers";
        return create_object("HttpClientDataProvider::HttpClientDataProvider", getAsync(), url, req_opts);
    }

    #! Returns @ref True, as the connection returns a data provider with the \c getDataProvider() method
    /** @return @ref True, as the connection returns a data provider with the \c getDataProvider() method

        @see @ref getDataProvider()
    */
    bool hasDataProvider() {
        return True;
    }

    #! returns @ref True, since this connection type supports the %Qore @ref Qore::Socket "Socket-based" polling API
    /** @return @ref True

        @since ConnectionProvider 1.7
    */
    bool supportsPollingApi() {
        return True;
    }

    #! Called to start the connection if the connection supports the polling API
    /** If the \c ping_method and \c ping_path options are set, an @ref HttpPingPollOperation is returned that sends
        a ping request with non-blocking I/O using \c HttpClientIo (supporting HTTP/1.1, HTTP/2, and HTTP/3),
        otherwise the operation returned by @ref Qore::HTTPClient::startPollConnect() "HTTPClient::startPollConnect()"
        is returned, which establishes a connection to the server

        @param logger an optional logger for the poll operation

        @return a socket poll operation object that will allow the connection goal to be reached with polling

        @throw HTTP-NEGOTIATE-AUTH-ERROR the \c negotiate_auth option is set
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see
        @ref ConnectionProvider::AbstractConnection::requireSandboxAccess()
        "AbstractConnection::requireSandboxAccess()"

        @see supportsPollingApi()

        @since ConnectionProvider 1.7
    */
    Qore::AbstractPollOperation startPollConnect(*Logger::LoggerInterface logger) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            requireSandboxAccess(True);
        }
        # the module's code starts the poll operation only for code that may use the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        checkRawHttpNegotiateUnsupported();
        *hash<auto> given = bindEnvReferences(opts);
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        if (opts.ping_method && opts.ping_path) {
            hash<auto> headers;
            headers += opts.headers;
            headers += opts.ping_headers;
            try {
                return givePathErrors(new HttpPingPollOperation(url, opts.ping_method, opts.ping_path,
                    limitClientOptions(given{keys ConnectionScheme.options} + {"url": url}, True), headers,
                    (opts.ping_method == "GET" ? NOTHING : opts.ping_body), logger, "HTTP-PING-ERROR",
                    "HttpConnection"));
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }
        if (!opts.ping_method && HttpProxyPingPollOperation::applies(url, opts.proxy)) {
            hash<auto> ping_opts = limitClientOptions(given{keys ConnectionScheme.options} + {"url": url}, True);
            try {
                return givePathErrors(new HttpProxyPingPollOperation(getProxyPingConnectionManager(url, ping_opts,
                    logger), url, ping_opts, logger, "HTTP-PING-ERROR"));
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }
        object client = getPollImpl();
        try {
            return client.startPollConnect();
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Performs the internal ping
    /** For a plain \c http:// target through an HTTP proxy without \c ping_method, sends one \c HEAD request through
        the proxy (see @ref HttpProxyPingPollOperation); otherwise connects with @ref get().
    */
    private pingImpl() {
        checkRawHttpNegotiateUnsupported();
        *hash<auto> given = bindEnvReferences(opts);
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        if (!opts.ping_method && HttpProxyPingPollOperation::applies(url, opts.proxy)) {
            hash<auto> ping_opts = limitClientOptions(given{keys ConnectionScheme.options} + {"url": url}, True);
            HttpProxyPingPollOperation::pingSync(getProxyPingConnectionManager(url, ping_opts, logger), url,
                ping_opts, logger, "HTTP-PING-ERROR");
            return;
        }
        get();
    }

    #! Returns @ref True since HTTP connections support the async request API
    /** @return @ref True

        @since ConnectionProvider 3.0
    */
    bool supportsAsyncRequestApi() {
        return True;
    }

    #! Starts a non-blocking HTTP request on the connection
    /** @param method the HTTP method (GET, POST, PUT, DELETE, PATCH, etc.)
        @param path the request path
        @param body the request body
        @param headers optional request headers
        @param logger an optional logger interface

        @return a poll operation for the async request

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see
        @ref ConnectionProvider::AbstractConnection::requireSandboxAccess()
        "AbstractConnection::requireSandboxAccess()"

        @since ConnectionProvider 3.0
    */
    Qore::AbstractPollOperation startPollRequest(string method, string path, auto body,
            *hash<auto> headers, *Logger::LoggerInterface logger) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            requireSandboxAccess(True);
        }
        # the module's code starts the request only for code that may use the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        checkRawHttpNegotiateUnsupported();
        *hash<auto> given = bindEnvReferences(opts);
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        hash<auto> req_headers;
        req_headers += opts.headers;
        req_headers += headers;
        try {
            return givePathErrors(new HttpRequestPollOperation(url, method, path, body,
                limitClientOptions(given{keys ConnectionScheme.options} + {"url": url}, True), req_headers, logger));
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Returns options for creating a new connection
    *hash<auto> getConnectionOptions(*hash<auto> rtopts) {
        # the CA certificate data, and a CA file location that no client reads, are given as a trust store (qore#8969)
        try {
            return has_env_permission
                ? getPermittedConnectionOptions()
                : HttpClientIo::http_client_ca_trust_options(limitClientOptions({"url": url}
                    + bindEnvReferences(opts), True), "CONNECTION-OPTION-ERROR");
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Returns options for creating a new connection with the host's permission for environment variables
    /** A reference in a location of CA certificates is read for the trust store
    */
    private:internal hash<auto> getPermittedConnectionOptions() {
        *EnvReferenceGrant env_grant = grantEnvReferencesInModule(new ConnectionModuleKey());
        return HttpClientIo::http_client_ca_trust_options(limitClientOptions({"url": url}
            + bindEnvReferences(opts), True), "CONNECTION-OPTION-ERROR");
    }

    #! Sets child data provider capabilities
    private setChildCapabilities() {
        children_can_support_apis = True;
    }

    #! returns an @ref Qore::HTTPClient object
    /** @param connect if @ref True "True" then a connection is made by calling @ref Qore::HTTPClient::connect() before returning the object
        @param rtopts this connection type does not accept any runtime option, so this parameter is ignored
    */
    #! Returns @ref True: the clients of the connection are bound to its creator's target by its creator proof
    /** The HTTP client that the connection creates for restricted code that was lent it is the creator's, bound to its
        origin and proxy (qore#7262), so AbstractConnection::getLentTargetSource() does not confine such code to the
        members that the connection's creator set (qore#7327)
    */
    private bool hasCreatorBoundClients() {
        return True;
    }

    #! Returns @ref True: an @ref Qore::HTTPClient "HTTPClient" refuses the paths to code without file access
    /** @since %ConnectionProvider 3.26
    */
    private bool syncClientNeedsFileAccess() {
        return True;
    }

    private Qore::HTTPClient getImpl(bool connect = True, *hash<auto> rtopts) {
        checkRawHttpNegotiateUnsupported();
        hash<auto> copts = getConnectionOptions();
        HTTPClient sc(copts.ssl_cert_path || copts.ssl_key_path ? HttpConnection::getTlsFileOptions(copts) : copts);
        # the client connects outside HttpClientIo: code restricted from NETWORK that was lent the connection may
        # connect only to the connection's own target, also if it changed the connection's members (qore#7262)
        # the target only (scheme, host and port): the credentials and path, which the calling code can set, are not
        # given to the check (qore#7236)
        checkLentNetworkTarget(sc.getURL(UC_TARGET), sc.getProxyURL(UC_TARGET));
        if (connect) {
            sc.connect();
        }

        return sc;
    }

    #! Checks the target and the proxy that the async client is created for for a restricted borrower (qore#7862)
    /** The connection's members, which a restricted borrower can change, name the target; the manager that the
        connection creates for it is bound to the creator's, as the synchronous client is (see getImpl())

        @throw PERMISSION-DENIED the target or the proxy is not the one that the connection's creator gave
    */
    private checkLentAsyncTarget() {
        # the target only (scheme, host and port): the credentials and path, which the calling code can set, are not
        # given to the check (qore#7236); the manager is created from the url and the proxy option (see
        # getAsyncImpl()), which are checked, and no client is created from the connection's options here (qore#7499)
        *string proxy = opts.proxy.val() ? getLentTargetUrl(opts.proxy) : NOTHING;
        checkBorrowerTarget(getLentTargetUrl(url), proxy);
    }

    #! Returns an async HTTP connection manager
    /** The manager uses the process-wide async I/O controller and establishes and pools connections lazily.
        Therefore \a connect is accepted for API compatibility but has no effect. Pass this connection's
        @ref url to the manager's request methods; the manager uses URLs per request so that one manager can pool
        connections for multiple endpoints.

        HTTPClient options that have HttpClientIo equivalents are preserved, including protocol selection,
        connect and request timeouts, proxy and redirect handling, TLS verification, and mutual TLS credentials.

        @param connect ignored; connections are established on demand
        @param rtopts this connection type does not accept runtime options

        @return a @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager"

        @since ConnectionProvider 3.1
    */
    private HttpClientIo::HttpClientConnectionManager getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        checkRawHttpNegotiateUnsupported();
        return HttpConnection::getAsyncConnectionManager(bindEnvReferences(opts), logger, url);
    }

    #! Returns an async HTTP connection manager for the given HTTP connection options
    /** HTTPClient options that have HttpClientIo equivalents are used, including protocol selection
        (\c http_version), connect and request timeouts (\c connect_timeout and \c timeout), proxy and redirect
        handling (\c proxy, \c max_redirects, and \c redirect_passthru), the TLS client options of
        @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions" (see getAsyncTlsManagerOptions()),
        \c max_response_body_size, and \c assume_encoding.  The request options
        \c headers, \c username, \c password, \c error_passthru, and \c pre_encoded_urls apply to requests and
        are used by the data provider (see @ref DataProviderRequestOptions) and by the poll operations of this
        module; other options are ignored.

        @param opts @ref HttpConnection options
        @param logger an optional logger for the connection manager
        @param url the URL of the target, if known: a connection object that creates the manager in
        @ref ConnectionProvider::AbstractConnection::get() "get()" or
        @ref ConnectionProvider::AbstractConnection::getAsync() "getAsync()" grants it the proof of the code that
        created the connection only for the connection's target (see
        @ref HttpClientIo::HttpClientCreatorProof::forClient() "HttpClientCreatorProof::forClient()")

        @return a new @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager"; connections are
        established on demand

        @throw HTTPCLIENT-OPTION-ERROR an invalid \c http_version value was given; a TLS client option is invalid
        (see getAsyncTlsManagerOptions())
        @throw SENSITIVE-HEADER-ERROR a name of the \c sensitive_headers option is not a non-empty string or contains a
        control character

        @since ConnectionProvider 3.1
    */
    static HttpClientIo::HttpClientConnectionManager getAsyncConnectionManager(*hash<auto> opts,
            *Logger::LoggerInterface logger, *string url) {
        # a string that is not valid in its encoding is no version, and cannot be looked up (a UTF-16 string raises
        # ENCODING-CONVERSION-ERROR) nor written (qore#9006)
        *string protocol = DataProvider::AbstractDataProvider::isEncodingInvalid(opts.http_version)
            ? NOTHING : AsyncHttpVersionMap{opts.http_version ?? "auto"};
        if (!protocol) {
            throw "HTTPCLIENT-OPTION-ERROR", sprintf("invalid http_version %s; expecting one of: %y",
                DataProvider::AbstractDataProvider::getErrorValue(opts.http_version), keys AsyncHttpVersionMap);
        }
        hash<HttpClientIo::HttpClientConnectionManagerOptions> async_opts =
            <HttpClientIo::HttpClientConnectionManagerOptions>{
                "protocol": protocol,
                "redirect_passthru": exists opts.redirect_passthru
                    && HttpClientIo::http_client_bool_option("redirect_passthru", opts.redirect_passthru),
                "logger": logger,
            };
        # the TLS client options: verification (without ssl_verify_cert, the process-wide TLS verification mode
        # applies, qore#8721), trust, the pinned certificate and the client certificate and key (qore#9124)
        hash<auto> tls_opts = HttpConnection::getAsyncTlsManagerOptions((exists url ? {"url": url} : {}) + opts);
        async_opts += tls_opts;
        # timeout options may be given as relative dates or as integer numbers of milliseconds
        if (opts.connect_timeout) {
            timeout connect_timeout = opts.connect_timeout;
            async_opts.connect_timeout = connect_timeout;
        }
        if (opts.timeout) {
            timeout request_timeout = opts.timeout;
            async_opts.request_timeout = request_timeout;
        }
        if (exists opts.max_redirects) {
            async_opts.max_redirects = opts.max_redirects;
        }
        if (exists opts.max_response_body_size) {
            async_opts.max_response_body_size = opts.max_response_body_size;
        }
        if (opts.assume_encoding) {
            async_opts.assume_encoding = opts.assume_encoding;
        }
        if (opts.proxy.val()) {
            async_opts.proxy_url = opts.proxy;
        }
        # headers that carry credentials by their names are bound to the origin without being declared; the declared
        # names are checked here too, as the options can be given without a connection object
        if (exists opts.sensitive_headers) {
            list<string> sh = HttpClientIo::HttpClientConnectionManager::checkSensitiveHeaderNames(
                opts.sensitive_headers);
            if (sh) {
                async_opts.sensitive_headers = sh;
            }
        }

        # the manager of a connection is the creator's, bound to its target, and to its proxy and CA locations, also
        # when restricted code that was lent the connection uses it (see AbstractConnection::getAsync(), qore#7262)
        *HttpClientIo::HttpClientCreatorProof proof = HttpClientIo::HttpClientCreatorProof::forClient(url,
            HttpConnection::getAsyncProofOptions(opts, tls_opts));
        return proof
            ? new HttpClientIo::HttpClientConnectionManager(async_opts, proof)
            : new HttpClientIo::HttpClientConnectionManager(async_opts);
    }

    #! Returns the options of a connection manager for the TLS client options of a client's options
    /** A client that creates an @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager" from a
        selection of its caller's options gives it all of the caller's TLS client options with this method, so that
        none of them is dropped (qore#9124); it takes the options of
        @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions", by the names of
        @ref Qore::HTTPClient "HTTPClient" and @ref restclientiointro "RestClientIo", checked with
        @ref HttpClientIo::http_client_tls_client_options() "http_client_tls_client_options()":
        - the verification of the server, the CA certificates and the pinned certificate are converted with
          @ref HttpClientIo::http_client_tls_manager_options() "http_client_tls_manager_options()"
          (\c ssl_verify_cert, \c ssl_verify_mode, \c accept_all_certs, \c ssl_ca_file, \c ssl_ca_path,
          \c ssl_trust_store, \c ssl_pinned_cert)
        - the client certificate (\c ssl_cert_data, or else \c ssl_cert_path) and its private key (\c ssl_key_data,
          or else \c ssl_key_path, with \c ssl_key_password) are loaded now, into the \c client_cert and \c client_pk
          members; a path is a location read with \c FileLocationHandler (a bare path or any registered scheme), as
          text, or as binary (DER) data with \c ssl_cert_der or \c ssl_key_der

        The client certificate and key are read when this method is called, by the calling code, so the sandbox
        restrictions of the calling code apply to the locations (\c FileLocationHandler refuses a file location to
        code restricted from the file system); a client that creates its manager again (to reconnect) keeps the
        result and gives it to each manager, so that the files are not read again.  A client gives the CA
        locations to @ref HttpClientIo::HttpClientCreatorProof::forClient() "HttpClientCreatorProof::forClient()"
        too (see getAsyncProofOptions()), as the proof of a manager is bound to them.

        @param opts the client's options
        @param allow_verify_opt_out if @ref False "False", an option that turns the verification of the server off
        raises an exception (see @ref HttpClientIo::http_client_tls_client_options()
        "http_client_tls_client_options()")

        @return the options of @ref HttpClientIo::HttpClientConnectionManagerOptions
        "HttpClientConnectionManagerOptions" that the TLS client options give, to be added to the manager's options

        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not the
        value
        @throw PERMISSION-DENIED the calling code may not read the location of the client certificate or key

        @par Example:
        @code{.py}
hash<auto> mgr_opts = <HttpClientIo::HttpClientConnectionManagerOptions>{
    "connect_timeout": 10s,
} + HttpConnection::getAsyncTlsManagerOptions(opts);
        @endcode

        @since ConnectionProvider 3.2
    */
    static hash<auto> getAsyncTlsManagerOptions(*hash<auto> opts, bool allow_verify_opt_out = True) {
        hash<auto> tls = HttpClientIo::http_client_tls_client_options(opts, allow_verify_opt_out);
        hash<auto> rv = HttpClientIo::http_client_tls_manager_options(tls);
        *SSLCertificate cert = HttpConnection::getAsyncSslCertificate(tls);
        if (cert) {
            rv.client_cert = cert;
        }
        *SSLPrivateKey key = HttpConnection::getAsyncSslPrivateKey(tls);
        if (key) {
            rv.client_pk = key;
        }
        return rv;
    }

    #! Returns the options that the creator proof of a client's connection manager is bound to
    /** @param opts the client's options, for its \c proxy option
        @param tls_mgr_opts the result of getAsyncTlsManagerOptions() for the client, for its CA locations

        @return the options to give to @ref HttpClientIo::HttpClientCreatorProof::forClient()
        "HttpClientCreatorProof::forClient()": \c proxy, \c ssl_ca_file and \c ssl_ca_path

        @since ConnectionProvider 3.2
    */
    static hash<auto> getAsyncProofOptions(*hash<auto> opts, *hash<auto> tls_mgr_opts) {
        return {
            "proxy": opts.proxy,
            "ssl_ca_file": tls_mgr_opts.ssl_ca_file,
            "ssl_ca_path": tls_mgr_opts.ssl_ca_path,
        };
    }

    #! Loads the configured client certificate for HttpClientIo
    private static *SSLCertificate getAsyncSslCertificate(*hash<auto> opts) {
        *data cert_data = opts.ssl_cert_data;
        if (!exists cert_data && opts.ssl_cert_path.val()) {
            cert_data = HttpConnection::getAsyncSslFileData("ssl_cert_path", opts.ssl_cert_path, opts.ssl_cert_der);
        }
        return exists cert_data ? new SSLCertificate(cert_data) : NOTHING;
    }

    #! Loads the configured client private key for HttpClientIo
    private static *SSLPrivateKey getAsyncSslPrivateKey(*hash<auto> opts) {
        *data key_data = opts.ssl_key_data;
        if (!exists key_data && opts.ssl_key_path.val()) {
            key_data = HttpConnection::getAsyncSslFileData("ssl_key_path", opts.ssl_key_path, opts.ssl_key_der);
        }
        return exists key_data ? new SSLPrivateKey(key_data, opts.ssl_key_password) : NOTHING;
    }

    #! Returns the options for a client that reads the files of its TLS client certificate and key by their names
    /** @ref Qore::HTTPClient "HTTPClient" reads the files of the \c ssl_cert_path and \c ssl_key_path options when it
        is created and replaces no references to environment variables in them: the content of a file whose location has
        a reference is given as \c ssl_cert_data or \c ssl_key_data instead.

        @param opts the options of the client
        @param file_access if the caller has decided itself that the calling code may use the files

        @return the options to give to the constructor of the client only: they can have the content of the key; a
        location is kept for code that is restricted from the file system, as the client refuses it to such code

        @throw an error of the read; its description names the option and the cause, but not the location

        @since ConnectionProvider 3.42
    */
    static hash<auto> getTlsFileOptions(hash<auto> opts, bool file_access = False) {
        foreach string name in (("cert", "key")) {
            string path = "ssl_" + name + "_path";
            if (opts{path}.typeCode() != NT_STRING || !has_env_reference(opts{path})) {
                continue;
            }
            string location = remove opts{path};
            if (!exists opts{"ssl_" + name + "_data"}) {
                if (!file_access && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
                    # the client refuses the location to code that is restricted from the file system, as it refuses
                    # one without a reference
                    opts{path} = location;
                    continue;
                }
                *data content = HttpConnection::getAsyncSslFileData(path, location, opts{"ssl_" + name + "_der"});
                if (exists content) {
                    opts{"ssl_" + name + "_data"} = content;
                }
            }
        }
        return opts;
    }

    #! Loads data through FileLocationHandler without introducing a static module dependency
    /** @param opt the name of the option that gives the location
        @param location the location
        @param binary @ref True to read binary data

        @return the data read, or nothing if the location is empty with the values of its references to environment
        variables, as the option counts as not set then

        @throw an error of the read: its code is that of the read, and its message names the option and the cause, but
        not the location, which is a path of the system that runs the client (qore#9124)
    */
    private static *data getAsyncSslFileData(string opt, string location, *bool binary) {
        load_module("FileLocationHandler");
        Class c = Class::forName("FileLocationHandler");
        StaticMethod m = c.getStaticMethod(binary ? "getBinaryFileFromLocation" : "getTextFileFromLocation");
        try {
            return EnvReferenceProof::readLocation(location, *data sub (string l) {
                return l.val() ? m.call(l) : NOTHING;
            });
        } catch (hash<ExceptionInfo> ex) {
            # the cause is given by the error number of a system error, and by the error code otherwise
            throw ex.err, sprintf("the location of the %y option cannot be read: %s", opt,
                ex.arg.typeCode() == NT_INT ? strerror(ex.arg) : ex.err);
        }
    }

    #! Rejects Kerberos/SPNEGO authentication for raw HTTPClient paths
    private checkRawHttpNegotiateUnsupported() {
        if (opts.negotiate_auth) {
            throw "HTTP-NEGOTIATE-AUTH-ERROR",
                "HttpConnection returns raw HTTPClient objects, which do not support negotiate_auth; use "
                "RestConnection for Kerberos/SPNEGO HTTP Negotiate authentication";
        }
    }

    #! Returns an \c "http" or \c "https" scheme redirect for the given path
    /** @param path the path relative to any path in the connection URL
        @param write @ref True if the location will be written to

        @return a @ref FileLocationRedirect hash for the connection's HTTP scheme; its \c fixed_opts names the
        options of @ref HttpFileLocationFixedOptions (the proxy, the client certificate and key, the pinned server
        certificate, the TLS verification and the response body size limit), so that the options of a \c conn://
        location cannot set other values for them than the connection's, and its \c secret_opts names those of
        @ref HttpFileLocationSecretOptions, which a location cannot give at all

        Connection options that the \c FileLocationHandler HTTP handler also understands are forwarded in the
        redirect so that TLS settings, timeouts, the response body size limit, and any proxy configured on the
        connection are honored.  The user name and password of the connection's URL, or else its \c username and
        \c password options, are given in the location's user information, so that the requests of its locations
        are sent with them.  A \c "\@" in the path is percent-encoded (as \c "\%40"), so that the path cannot be taken
        for user information and change the target of the location.

        @throw LOCATION-ERROR the path resolves outside the connection's base path; the user name or the password
        has a character that the user information of a location cannot carry (see
        @ref AbstractConnection::checkFileLocationUserInfo())

        @note
        - Kerberos/SPNEGO connections are not redirected; \c negotiate_auth cannot be expressed in a location string
          and raw \c HTTPClient paths reject it in any case.  Such connections fall through to the next resolution
          tier
        - The returned location may carry credentials; it must never appear in error messages or log output

        @since ConnectionProvider 3.1
    */
    private *hash<FileLocationRedirect> getFileLocationRedirectImpl(string path, bool write) {
        # negotiate_auth cannot be expressed in a location string; let a later tier handle these connections
        if (opts.negotiate_auth) {
            return;
        }

        # a "@" in the path could be taken for the end of user information, which would change the target of the
        # location; percent-encoded, it is sent as part of the path (qore#8931)
        string file_path = replace(AbstractConnection::getConfinedFileLocationPath(name, urlh.path ?? "/", path),
            "@", "%40");

        # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
        string host = format_url_host(urlh.host);
        # the credentials of the URL, or else those of the username and password options, as for the connection's
        # own clients (qore#8931)
        string authority;
        if (urlh.username.val() && urlh.password.val()) {
            AbstractConnection::checkFileLocationUserInfo(name, urlh.username, urlh.password);
            authority = sprintf("%s:%s@%s", urlh.username, urlh.password, host);
        } else if (opts.username.val() && opts.password.val()) {
            AbstractConnection::checkFileLocationUserInfo(name, opts.username, opts.password);
            # the options are not encoded, and the user information of the location is percent-decoded (qore#9200)
            authority = sprintf("%s:%s@%s", encode_url(opts.username, True), encode_url(opts.password, True), host);
        } else {
            authority = host;
        }
        if (urlh.port) {
            authority += sprintf(":%d", urlh.port);
        }

        # forward only options that are actually set; a hash slice would include unset keys with no value, which
        # the target handler would then treat as explicitly-supplied values; without ssl_verify_cert, the
        # process-wide TLS verification mode applies; a location option cannot set another TLS verification, proxy,
        # client certificate or key, pinned certificate or response body size limit than the connection's
        # (qore#8893, qore#8931)
        *hash<auto> given = bindEnvReferences(opts);
        return <FileLocationRedirect>{
            "scheme": urlh.protocol.val() ? urlh.protocol : "http",
            "location": authority + file_path,
            "opts": (map {$1: given{$1}}, HttpFileLocationOptions, exists given{$1}),
            "fixed_opts": HttpFileLocationFixedOptions,
            "secret_opts": HttpFileLocationSecretOptions,
        };
    }

    #! Returns connection features
    private *hash<string, bool> getFeaturesImpl() {
        return {
            AbstractConnection::CF_FILE_LOCATIONS: True,
        };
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
} # ConnectionProvider namespace
