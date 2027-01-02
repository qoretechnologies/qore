# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ImapConnection.qc IMAP connection class

/*  ImapConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace ImapClient {
#! Class for IMAP connections; returns an object of class @ref ImapClient::ImapClient "ImapClient"
/** Supports the polling API, so connections can be monitored without holding a thread.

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

    @since %ImapClient 1.0
*/
public class ImapConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("ImapClient",
            "ImapConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "IMAP connection",
            "short_desc": "A connection to an IMAP server",
            "desc": "A connection to an IMAP4rev1 server for reading and managing email.\n\n"
                "IMAP keeps messages on the server, so mail can be searched, retrieved, flagged, and "
                "moved without downloading and deleting it. This is the standard way to integrate with "
                "email providers that do not publish their own API",
            "cls": Class::forName("ImapConnection"),
            "schemes": {
                "imaps": True,
                "imap": True,
            },
            "options": {
                "auth_mechanism": <ConnectionOptionInfo>{
                    "display_name": "Auth mechanism",
                    "short_desc": "Forces a specific SASL authentication mechanism",
                    "type": "string",
                    "desc": "Forces a specific SASL authentication mechanism instead of selecting one "
                        "from the mechanisms the server advertises in its `CAPABILITY` response.\n\n"
                        "Leave this at `auto` unless a server advertises a mechanism it cannot actually "
                        "complete; the automatic selection uses the capability list read after "
                        "`STARTTLS` and again after login, which is the list that reflects what the "
                        "connection really supports",
                    "default_value": ImapClient::AuthMechanismAuto,
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": ImapClient::AuthMechanismAuto,
                            "display_name": "Automatic",
                            "desc": "Select the mechanism from the server's `CAPABILITY` list",
                        }, <AllowedValueInfo>{
                            "value": ImapClient::AuthMechanismPlain,
                            "display_name": "SASL PLAIN",
                            "desc": "Username and password authentication with SASL `PLAIN`, falling "
                                "back to `LOGIN` on servers without `SASL-IR`",
                        }, <AllowedValueInfo>{
                            "value": ImapClient::AuthMechanismXoauth2,
                            "display_name": "SASL XOAUTH2",
                            "desc": "OAuth2 bearer-token authentication with SASL `XOAUTH2`; requires "
                                "the `token` option",
                        }, <AllowedValueInfo>{
                            "value": ImapClient::AuthMechanismOauthBearer,
                            "display_name": "SASL OAUTHBEARER",
                            "desc": "OAuth2 bearer-token authentication with SASL `OAUTHBEARER` "
                                "([RFC 7628](https://datatracker.ietf.org/doc/html/rfc7628)); requires "
                                "the `token` option",
                        },
                    ),
                },
                "connect_timeout": <ConnectionOptionInfo>{
                    "display_name": "Connect timeout",
                    "short_desc": "The connect timeout in milliseconds",
                    "type": "timeout",
                    "desc": "The connect timeout in milliseconds",
                    "default_value": DefaultConnectTimeout.durationMilliseconds(),
                },
                "io_timeout": <ConnectionOptionInfo>{
                    "display_name": "I/O timeout",
                    "short_desc": "The I/O timeout in milliseconds",
                    "type": "timeout",
                    "desc": "The I/O timeout in milliseconds",
                    "default_value": DefaultIoTimeout.durationMilliseconds(),
                },
                "max_response_size": <ConnectionOptionInfo>{
                    "display_name": "Maximum response size",
                    "short_desc": "The maximum accepted size of a single IMAP response in bytes",
                    "type": "int",
                    "desc": "The maximum accepted size of a single IMAP response in bytes.\n\n"
                        "This bounds memory use when talking to a broken or hostile server; raise it "
                        "when retrieving very large messages or attachments",
                    "default_value": DefaultMaxResponseSize,
                },
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "The password for authentication",
                    "type": "string",
                    "desc": "The password for authentication; conflicts with the `token` option",
                    "sensitive": True,
                },
                # the CA certificates that verify the server, in a file or in the option itself (qore#8969)
                "ssl_ca_cert_data": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_cert_data,
                "ssl_ca_file": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_ca_file,
                # no default value: without it, the process-wide TLS verification mode applies (qore#8744)
                "ssl_verify_cert": ConnectionProvider::HttpConnection::ConnectionScheme.options.ssl_verify_cert,
                "tls": <ConnectionOptionInfo>{
                    "display_name": "Use STARTTLS?",
                    "short_desc": "Issue the STARTTLS command after connecting with insecure connections",
                    "type": "bool",
                    "desc": "Issue the `STARTTLS` command after connecting with insecure connections; "
                        "ignored when the `imaps` scheme is used, since that connection is already "
                        "secure",
                },
                "token": <ConnectionOptionInfo>{
                    "display_name": "Authorization token",
                    "short_desc": "An OAuth2 bearer token for SASL XOAUTH2 / OAUTHBEARER logins",
                    "type": "string",
                    "desc": "An OAuth2 bearer token to use for authentication.\n\n"
                        "When set, the connection authenticates with a bearer-token SASL mechanism "
                        "(`XOAUTH2` or `OAUTHBEARER`) instead of a password, which is what providers "
                        "that have retired password logins require.\n\n"
                        "**Requires the `username` option** and conflicts with the `password` option. "
                        "Access tokens expire; refresh them on the connection rather than relying on a "
                        "token captured once",
                    "sensitive": True,
                },
                "username": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "The username for authentication",
                    "type": "string",
                    "desc": "The username for authentication; always required",
                },
            },
        });
    }

    #! creates the ImapConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes
        @param options connection options

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    constructor(string name, string description, string url, hash<auto> attributes = {},
            hash<auto> options = {})
            : AbstractConnectionWithInfo(name, description, url, attributes, options) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! creates the ImapConnection object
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
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # a CA file that holds a private key or no PEM certificate is refused here, as by HttpConnection (qore#9124)
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! returns \c "imap"
    string getType() {
        return "imap";
    }

    #! Returns @ref nothing: the client refuses the size 0 (see AbstractConnection::getClientLimits(); qore#10305)
    private *int getZeroSizeMeaningImpl(string option) {
        return NOTHING;
    }

    #! returns @ref True as this connection returns a data provider with the @ref getDataProvider() method
    bool hasDataProvider() {
        return True;
    }

    #! returns a data provider object for this connection
    /** No connection is made: the client connects when the first request needs it

        @param constructor_options any additional constructor options for the data provider

        @return a \c ImapClientDataProvider object for this connection
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # to avoid circular dependencies, this object loads the ImapClientDataProvider module and creates the data
        # provider object dynamically
        # the data provider is created from the connection's members: for restricted code that was lent the connection,
        # from its creator's members, and with options that cannot change the target (qore#7327)
        getLentDataProviderSource(constructor_options);
        load_module("ImapClientDataProvider");
        return create_object("ImapClientDataProvider::ImapClientDataProvider", getAsync(False));
    }

    #! Sets child data provider capabilities
    private setChildCapabilities() {
        children_can_support_apis = True;
        children_can_support_observers = True;
    }

    #! returns @ref True, since this connection type supports the polling API
    bool supportsPollingApi() {
        return True;
    }

    #! Called to start a non-blocking polling ping operation on the remote IMAP server
    /** @param logger an optional logger for the polling operation

        @return a socket poll operation object that will allow the connection goal to be reached with
        polling

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see
        @ref ConnectionProvider::AbstractConnection::requireSandboxAccess()
        "AbstractConnection::requireSandboxAccess()"

        @see supportsPollingApi()
    */
    Qore::AbstractPollOperation startPollConnect(*Logger::LoggerInterface logger) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            requireSandboxAccess(True);
        }
        # the client is created from the connection's members, which restricted code that was lent the connection can
        # change: for such code, from a private copy with its creator's target (qore#7327)
        *EnvReferenceGrant env_grant = has_env_permission ? grantEnvReferences() : NOTHING;
        return new ImapPingPollOperation(cast<ImapConnection>(getLentTargetSource()).getImpl(False));
    }

    #! Performs a blocking ping operation on the IMAP server
    /** Connects, authenticates, and sends a \c NOOP to verify the connection is working.
    */
    private pingImpl() {
        # for restricted code that was lent the connection, the client is created from a private copy with its
        # creator's target (qore#7327)
        ImapPingPollOperation op(cast<ImapConnection>(getLentTargetSource()).getImpl(False));
        execPollOperation(op, sprintf("imap-ping:%s", name));
    }

    #! The runtime options that replace the connection's own options for a client; see get()
    /** @since %ImapClient 1.10
    */
    const RuntimeOptions = ("logger", "connect_timeout", "io_timeout", "max_response_size");

    #! returns an @ref ImapClient::ImapClient "ImapClient" object
    /** @param connect if @ref True, \c ImapClient::connect() is called
        @param rtopts runtime options for the connection

        These runtime options replace the connection's own: \c logger, \c connect_timeout, \c io_timeout and
        \c max_response_size; other runtime options, such as credentials, are ignored, as is an
        option without a value.  Restricted code that was lent the connection may give only \c logger and
        \c connect_timeout of them (see @ref ConnectionProvider::AbstractConnection::get() "get()")

        @return an @ref ImapClient::ImapClient "ImapClient" object
    */
    private ImapClient getImpl(bool connect = True, *hash<auto> rtopts) {
        # the target and the credentials are always the connection's own
        ImapClient client(url, bindEnvReferences(opts) + {"logger": logger}
            + (map {$1.key: $1.value}, rtopts{RuntimeOptions}.pairIterator(), exists $1.value));
        if (connect) {
            client.connect();
        }
        return client;
    }

    #! Returns an IMAP client whose socket operations use the global async I/O controller
    /** @param connect if \c True, then the client is connected before returning
        @param rtopts runtime connection options

        @return an async-I/O-capable @ref ImapClient::ImapClient "ImapClient" object
    */
    private ImapClient getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        return getImpl(connect, rtopts);
    }

    #! Executes a polling operation synchronously through the global AsyncIoController
    private static execPollOperation(Qore::AbstractPollOperation op, string owner, timeout to = 30s) {
        *hash<SocketPollInfo> pi = op.continuePoll();
        if (!pi) {
            if (!op.goalReached()) {
                throw "ASYNC-IO-ERROR", sprintf("%s operation ended before reaching goal: %s", owner,
                    op.getState());
            }
            return;
        }

        hash<SocketPollResultInfo> result = AsyncIoController::exec(operation_info: <SocketPollOperationInfo>{
            "sock": pi.socket,
            "spop": op,
            "owner": owner,
            "to": to,
        });
        if (result.ex) {
            throw result.ex.err, result.ex.desc;
        }
        if (result.canceled) {
            throw "ASYNC-IO-CANCELED", sprintf("%s operation was canceled", owner);
        }
        if (!op.goalReached()) {
            throw "ASYNC-IO-ERROR", sprintf("%s operation ended before reaching goal: %s", owner,
                op.getState());
        }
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
