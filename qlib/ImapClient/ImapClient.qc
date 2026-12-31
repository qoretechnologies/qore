# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ImapClient.qc IMAP4rev1 client class

/*  ImapClient.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Provides an IMAP4rev1 client
/** This class uses a @ref Qore::Thread::Mutex "Mutex" to serialize access to the underlying socket and
    internal state, so it is safe to use from multiple threads.

    IMAP is a stateful protocol: @ref selectMailbox() establishes the mailbox that subsequent
    @ref fetch(), @ref search(), and flag operations act on. The connection is made implicitly by any
    method that needs it, so calling @ref connect() explicitly is optional.

    All I/O is non-blocking and executed through the async I/O controller; no thread is held per
    connection while waiting for the server.

    A command is written to one line, so a string that is written to a command with a NUL, CR or LF character,
    which would end the line and start another command (a mailbox name, a message set, a flag, search criteria or
    a command given to @ref sendCommand()), raises \c IMAP-SERVER-ERROR before anything is sent; see
    @ref quoteString() and @ref ImapClient::ImapCommandPollOperation "ImapCommandPollOperation".

    @since %ImapClient 1.0
*/
public class ImapClient inherits Logger::LoggerWrapper, ConnectionProvider::OptionHelper {
    public {
        #! accepted protocols
        const Protocols = {
            "imap": {"tls": False, "port": ImapPort},
            "imaps": {"tls": True, "port": ImapsPort},
        };

        #! Separator byte used in the SASL XOAUTH2 and OAUTHBEARER payloads
        const CtrlA = chr(1);

        #! Selects the SASL mechanism from the server's \c CAPABILITY list
        const AuthMechanismAuto = "auto";

        #! SASL \c PLAIN / \c LOGIN authentication with a username and password
        const AuthMechanismPlain = "PLAIN";

        #! SASL \c XOAUTH2 bearer-token authentication
        const AuthMechanismXoauth2 = "XOAUTH2";

        #! SASL \c OAUTHBEARER bearer-token authentication (RFC 7628)
        const AuthMechanismOauthBearer = "OAUTHBEARER";

        #! All supported values for the \c auth_mechanism option
        const AuthMechanisms = {
            AuthMechanismAuto: True,
            AuthMechanismPlain: True,
            AuthMechanismXoauth2: True,
            AuthMechanismOauthBearer: True,
        };
    }

    #! @cond nodoc
    private {
        #! the socket used for the session
        Socket sock();

        #! the connection target
        string connect;

        #! serializes access to the socket and internal state
        Mutex mutex();

        #! immediate TLS flag (imaps scheme)
        bool ssl = False;

        #! STARTTLS flag
        bool starttls = False;

        #! the TLS verification setting; NOTHING = the process-wide TLS verification mode applies (qore#8721)
        *bool ssl_verify_cert;

        #! the trust store of the CA certificates that verify the server; NOTHING = the system's CA certificates (qore#8969)
        *SSLTrustStore ca_trust_store;

        #! authentication credentials
        string user;
        *string pass;
        *string token;

        #! forced SASL mechanism
        string auth_mechanism = ImapClient::AuthMechanismAuto;

        #! optional client identification sent with the ID command
        *hash<string, string> client_id;

        #! I/O timeout in milliseconds
        timeout ioTimeout;

        #! connect timeout in milliseconds
        timeout connectTimeout;

        #! the maximum accepted response size in bytes
        int max_response_size;

        #! capabilities advertised by the server
        *hash<string, bool> capabilities;

        #! the currently-selected mailbox, if any
        *hash<ImapMailboxStatus> selected;

        #! command tag counter
        int tag_counter = 0;

        #! the tag of the active IDLE command, if the connection is idling
        *string idle_tag;

        #! monotonic microsecond timestamp when the current IDLE session started
        int idle_started_us = 0;

        #! the read operation pending on the idling connection
        *ImapIdleReadPollOperation idle_read;

        #! the queue delivering the pending IDLE read's result, or NOTHING if it already completed
        *Queue<hash<SocketPollResultInfo>> idle_queue;

        #! maximum length of a single debug log line
        const MaxDebugLine = 2048;
    }
    #! @endcond

    #! Creates the ImapClient object
    /** @par Example:
        @code{.py}
ImapClient imap("imaps://imap.example.com", {
    "username": "user@example.com",
    "token": access_token,
});
        @endcode

        @param url the URL of the IMAP server; accepted schemes are \c "imap" (port @ref ImapPort) and
        \c "imaps" (port @ref ImapsPort); if no scheme is given, \c "imap" is assumed
        @param opts options for the object; supported options:
        - \c auth_mechanism (string): forces a specific SASL mechanism instead of selecting one from the
          server's \c CAPABILITY list; one of @ref AuthMechanismAuto (the default),
          @ref AuthMechanismPlain, @ref AuthMechanismXoauth2, or @ref AuthMechanismOauthBearer
        - \c client_id (hash): field/value pairs sent with the \c ID command
          (<a href="https://datatracker.ietf.org/doc/html/rfc2971">RFC 2971</a>) after login
        - \c connect_timeout (int): the connect timeout in milliseconds
        - \c io_timeout (int): the I/O timeout in milliseconds
        - \c logger (@ref Qore::Logger::LoggerInterface "LoggerInterface"): a logger to use for logging
        - \c max_response_size (int): the maximum accepted size of a single response in bytes; defaults
          to @ref DefaultMaxResponseSize
        - \c password (string): the password for authentication; conflicts with the \c token option
        - \c ssl_ca_cert_data (string or binary): CA certificates in PEM format, or one in DER format, that the
          server is verified against instead of the CA certificates of the system; an empty value counts as not set
          (see @ref ConnectionProvider::AbstractConnection::getCaTrustStore() "AbstractConnection::getCaTrustStore()")
        - \c ssl_ca_file (string): a location of a file with CA certificates in PEM format, read when the client is
          created, that the server is verified against instead of the CA certificates of the system; an empty value
          counts as not set; with \c ssl_ca_cert_data, the server is verified against the certificates of both
        - \c ssl_verify_cert (bool): @ref True "True": verify the certificate chain and the host name of the server
          in TLS connections; @ref False "False": do not verify the server; if not given, the process-wide TLS
          verification mode applies (see set_global_tls_verify_mode()), which verifies the server by default, and
          the CA certificates of \c ssl_ca_file or \c ssl_ca_cert_data turn the verification on
        - \c token (string): an OAuth2 bearer token; conflicts with the \c password option
        - \c tls (bool): issue \c STARTTLS after connecting with an insecure connection
        - \c username (string): the username for authentication; always required

        @throw PARSE-URL-ERROR the URL could not be parsed
        @throw IMAP-URL-ERROR the scheme is unknown, or no target or username was given, or the username or
        password in the URL cannot be percent-decoded or has a control character, such as a line break (see
        @ref Util::decode_url_userinfo()), or cannot be sent as it is (see @ref checkCredentials())
        @throw IMAP-CONFIG-ERROR conflicting or incomplete authentication options were given, or the \c username,
        \c password or \c token option cannot be sent as it is (see @ref checkCredentials()), or the
        \c ssl_verify_cert option is not a boolean, or the \c ssl_ca_file or \c ssl_ca_cert_data option is invalid:
        it is not a string, or holds no certificate in PEM format, a private key or a malformed certificate
        @throw FILE-OPEN2-ERROR (or another error of the read) the location of the \c ssl_ca_file option cannot be read

        @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
            the network cannot create the client; a client that the host created and lent connects for the code that
            it is lent to (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)

        @throw PERMISSION-DENIED the target is a UNIX domain socket and the calling code is restricted from the file
            system (see @ref sandbox_caller_domains,
            <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
    */
    constructor(string url, *hash<auto> opts) [dom=NETWORK] {
        logger = remove opts.logger;

        hash<UrlInfo> hurl = parse_url(url, True);
        if (exists hurl.username) {
            hurl.username = decode_url_userinfo(hurl.username, False, "IMAP-URL-ERROR");
        }
        if (exists hurl.password) {
            hurl.password = decode_url_userinfo(hurl.password, True, "IMAP-URL-ERROR");
        }

        if (!hurl.protocol.val()) {
            if (!hurl.port && hurl.host[0] != "/") {
                hurl.port = ImapPort;
            }
        } else {
            *hash<auto> conf = Protocols.(hurl.protocol.lwr());
            if (!exists conf) {
                # the scheme is given only if it is one: it can hold the password of a URL without one (qore#8912)
                throw "IMAP-URL-ERROR", sprintf("unknown scheme %y in %y; known schemes: %y",
                    get_masked_url_scheme(hurl.protocol), mask_diagnostic_url(url), keys Protocols);
            }
            ssl = conf.tls;
            if (!hurl.port && hurl.host[0] != "/") {
                hurl.port = conf.port;
            }
        }

        if (!hurl.host.val()) {
            throw "IMAP-URL-ERROR", sprintf("no hostname was given in URL %y", mask_diagnostic_url(url));
        }

        if (string(int(hurl.host)) == hurl.host) {
            connect = sprintf("localhost:%d", hurl.host);
        } else if (hurl.host[0] != "/") {
            connect = sprintf("%s:%d", hurl.host, hurl.port);
        } else {
            connect = hurl.host;
        }
        # a UNIX domain socket is a file: not for a creator restricted from the file system (qore#6943)
        if (connect =~ /^\// && SandboxManager::isCallerRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", sprintf("the UNIX domain socket %y cannot be used: the calling code is "
                "restricted from the FILESYSTEM functional domain", connect);
        }

        *string username = getString(opts, "username");
        *string password = getString(opts, "password");
        *string tok = getString(opts, "token");

        if (hurl.username.val()) {
            if (!exists hurl.password) {
                throw "IMAP-URL-ERROR", sprintf("have a username but no password in IMAP URL %y",
                    mask_diagnostic_url(url));
            }
            if (username.val()) {
                throw "IMAP-CONFIG-ERROR", sprintf("username is set in URL %y and also as an option: %y",
                    mask_diagnostic_url(url), username);
            }
            if (tok.val()) {
                throw "IMAP-CONFIG-ERROR", sprintf("a token was given for URL %y that already carries a "
                    "username and password; to use a token, give the username as an option and leave the "
                    "credentials out of the URL", mask_diagnostic_url(url));
            }
            user = hurl.username;
            pass = hurl.password;
        } else {
            if (!username.val()) {
                throw "IMAP-URL-ERROR", sprintf("missing username option for IMAP connection %y",
                    mask_diagnostic_url(url));
            }
            user = username;
            if (tok.val()) {
                if (password.val()) {
                    throw "IMAP-CONFIG-ERROR", sprintf("cannot provide both a password and a token for "
                        "connection %y", mask_diagnostic_url(url));
                }
                token = tok;
            } else if (password.val()) {
                pass = password;
            } else {
                throw "IMAP-CONFIG-ERROR", sprintf("missing both password and token for connection %y",
                    mask_diagnostic_url(url));
            }
        }

        if (opts.auth_mechanism.val()) {
            string mech = opts.auth_mechanism;
            string norm = mech.lwr() == AuthMechanismAuto ? AuthMechanismAuto : mech.upr();
            if (!AuthMechanisms{norm}) {
                throw "IMAP-CONFIG-ERROR", sprintf("unknown auth_mechanism %y; known mechanisms: %y", mech,
                    keys AuthMechanisms);
            }
            auth_mechanism = norm;
        }

        if (opts.client_id) {
            client_id = opts.client_id;
        }

        connectTimeout = getInt(opts, "connect_timeout", False, DefaultConnectTimeout.durationMilliseconds());
        ioTimeout = getInt(opts, "io_timeout", False, DefaultIoTimeout.durationMilliseconds());
        max_response_size = getInt(opts, "max_response_size", False, DefaultMaxResponseSize);
        if (max_response_size <= 0) {
            throw "IMAP-CONFIG-ERROR", sprintf("max_response_size must be > 0; got %d", max_response_size);
        }

        if (opts.tls) {
            starttls = True;
        }

        if (exists opts.ssl_verify_cert) {
            if (opts.ssl_verify_cert.typeCode() != NT_BOOLEAN) {
                throw "IMAP-CONFIG-ERROR", sprintf("the ssl_verify_cert option must be a boolean; got type %y",
                    opts.ssl_verify_cert.type());
            }
            ssl_verify_cert = opts.ssl_verify_cert;
        }
        # the CA certificates that verify the server, the only trust of the client (qore#8969); a trust store turns the
        # verification on unless ssl_verify_cert is False, as for the HTTP clients
        ca_trust_store = ConnectionProvider::AbstractConnection::getCaTrustStore(opts, "IMAP-CONFIG-ERROR");
        if (ca_trust_store && !exists ssl_verify_cert) {
            ssl_verify_cert = True;
        }
        applySslVerifyCert(sock);

        # credentials that would end a command line or a SASL field are refused before they are used
        ImapClient::checkCredentials(user, pass, token, hurl.username ? "IMAP-URL-ERROR" : "IMAP-CONFIG-ERROR");

        logDbg("user: %y server: %y (%s)", user, connectMsg(), token ? "bearer token" : "password");
    }

    #! Disconnects if connected and destroys the object
    destructor() {
        try {
            disconnect();
        } catch (hash<ExceptionInfo> ex) {
            logDbg("ImapClient disconnect: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Returns the connection target string
    string getTarget() {
        return connect;
    }

    #! Returns the connection target for a log message or an exception: its host masked if it can hold credentials
    /** The compatibility reading of a URL can take text of its user information, with a password, for the host (ex:
        the host \c "user:password" of a URL that ends the user information without an \c "@"); see get_masked_host()
        (qore#8827)
    */
    private string connectMsg() {
        # a message is built in catch blocks and cleanup code, also on a thread whose cancellation is pending: this
        # method has no cancellation point and raises nothing (the target is split with string functions, as the
        # extraction of a regular expression is a cancellation point), and a target that cannot be given is masked
        try {
            # a UNIX domain socket path is given as get_masked_host() gives it: whole unless it holds an '@' or a ':',
            # as the compatibility reading can take a target that starts with a '/' from user information (ex:
            # "/user:password:80" of "imap:///user:password:80/x")
            if (connect =~ /^\//) {
                return get_masked_host(connect) ?? "<masked>";
            }
            int colon = connect.rfind(":");
            string port = colon >= 0 ? connect.substr(colon + 1) : "";
            return port =~ /^[0-9]+\z/
                ? sprintf("%s:%s", get_masked_host(connect.substr(0, colon)) ?? "", port)
                : (get_masked_host(connect) ?? "");
        } catch () {
            return "<masked>";
        }
    }

    #! Returns a hash with connection information used to build poll operations
    /** @return a hash with the following keys:
        - \c target: the connection target string
        - \c ssl: @ref True if an immediate TLS connection should be made
        - \c tls: @ref True if \c STARTTLS should be issued after connecting
        - \c user: the username for authentication
        - \c pass: the password, if any
        - \c token: the OAuth2 bearer token, if any
        - \c auth_mechanism: the configured SASL mechanism
        - \c max_response_size: the maximum accepted response size in bytes
        - \c ssl_verify_cert: the TLS verification setting, or @ref nothing if the process-wide TLS verification
          mode applies
    */
    hash<auto> getInfo() {
        return {
            "target": connect,
            "ssl": ssl,
            "tls": starttls,
            "user": user,
            "pass": pass,
            "token": token,
            "auth_mechanism": auth_mechanism,
            "max_response_size": max_response_size,
            "ssl_verify_cert": ssl_verify_cert,
        };
    }

    #! Applies the TLS verification setting of the client to the given socket
    /** If the client sets no verification (the \c ssl_verify_cert option was not given), the socket's verification is not
        changed, so that its own setting or the process-wide TLS verification mode applies (see
        set_global_tls_verify_mode()); the CA certificates of the \c ssl_ca_file and \c ssl_ca_cert_data options
        are the trust of the socket (see @ref Qore::Socket::setSslTrustStore() "Socket::setSslTrustStore()")

        @param sock the socket to configure before it connects
    */
    nothing applySslVerifyCert(Socket sock) {
        if (exists ssl_verify_cert) {
            sock.setSslVerifyMode(ssl_verify_cert ? SSL_VERIFY_PEER : SSL_VERIFY_NONE);
        }
        # the server is verified against the given CA certificates only (qore#8969)
        if (ca_trust_store) {
            sock.setSslTrustStore(ca_trust_store);
        }
    }

    #! Returns a new unconnected socket with the TLS verification setting of the client
    /** Used by the poll operations, which do not use the client's own socket
    */
    Socket createSocket() {
        Socket rv();
        applySslVerifyCert(rv);
        return rv;
    }

    #! Sets or clears the OAuth2 bearer token
    /** @param tok the OAuth2 bearer token, or @ref nothing to clear it

        @note
        - OAuth2 access tokens expire; use this method to install a refreshed token on an existing object
        - any password set for the connection is cleared, since the two are mutually exclusive
        - the new token takes effect on the next connection; it does not re-authenticate an open session
        - this method is subject to thread serialization

        @throw IMAP-CONFIG-ERROR the token contains a NUL or \c ^A character; see @ref checkCredentials()
    */
    setToken(*string tok) {
        AutoLock am(mutex);
        if (tok.val()) {
            ImapClient::checkCredentials(user, NOTHING, tok, "IMAP-CONFIG-ERROR");
            pass = NOTHING;
        }
        token = tok;
    }

    #! Returns the OAuth2 bearer token, if any
    *string getToken() {
        AutoLock am(mutex);
        return token;
    }

    #! Returns the server target (host:port) without credentials
    /** @since %ImapClient 1.8
    */
    string getConnectTarget() {
        return connect;
    }

    #! Returns the configured username (never the password or token)
    /** @since %ImapClient 1.8
    */
    string getUsername() {
        return user;
    }

    #! Returns the configured SASL mechanism
    string getAuthMechanism() {
        return auth_mechanism;
    }

    #! Returns the connection status
    bool isConnected() {
        return sock.isOpen();
    }

    #! Connects and authenticates
    /** It is not necessary to call this method explicitly; any method that needs a connection makes one.

        @throw IMAP-POLL-ERROR the server returned an error response
    */
    connect() {
        AutoLock am(mutex);
        connectIntern();
    }

    #! Disconnects from the server, sending \c LOGOUT if connected
    disconnect() {
        AutoLock am(mutex);
        disconnectIntern();
    }

    #! Closes the connection without sending \c LOGOUT
    forceDisconnect() {
        AutoLock am(mutex);
        if (sock.isOpen()) {
            sock.close();
        }
        capabilities = NOTHING;
        selected = NOTHING;
        idle_tag = NOTHING;
        idle_started_us = 0;
        idle_read = NOTHING;
        idle_queue = NOTHING;
    }

    #! Returns the capabilities advertised by the server
    /** @return a hash of capability names in upper case to @ref True

        @note connects if not already connected
    */
    hash<string, bool> getCapabilities() {
        AutoLock am(mutex);
        checkConnectedIntern();
        return capabilities ?? {};
    }

    #! Returns True if the server advertises the given capability
    /** @param cap the capability name; the comparison is case-insensitive

        @note connects if not already connected
    */
    bool hasCapability(string cap) {
        AutoLock am(mutex);
        checkConnectedIntern();
        return capabilities{cap.upr()} ?? False;
    }

    #! Returns the currently-selected mailbox status, if any
    *hash<ImapMailboxStatus> getSelectedMailbox() {
        AutoLock am(mutex);
        return selected;
    }

    #! Sends a \c NOOP command
    /** \c NOOP is also the standard way to poll for mailbox updates on a selected mailbox.
    */
    noop() {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern("NOOP");
    }

    #! Lists mailboxes matching a pattern
    /** @par Example:
        @code{.py}
foreach hash<ImapMailboxInfo> mb in (imap.listMailboxes()) {
    printf("%s (%s)\n", mb.name, mb.flags.join(", "));
}
        @endcode

        @param reference the reference name, normally an empty string
        @param pattern the mailbox name pattern; \c "*" matches at any depth, \c "%%" matches within one
        hierarchy level

        @return the matching mailboxes

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    list<hash<ImapMailboxInfo>> listMailboxes(string reference = "", string pattern = "*") {
        AutoLock am(mutex);
        checkConnectedIntern();
        return parseListResponse(commandIntern(sprintf("LIST %s %s", ImapClient::quoteString(reference),
            ImapClient::quoteString(pattern))), "LIST");
    }

    #! Lists subscribed mailboxes matching a pattern
    /** @param reference the reference name, normally an empty string
        @param pattern the mailbox name pattern

        @return the matching subscribed mailboxes

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    list<hash<ImapMailboxInfo>> listSubscribed(string reference = "", string pattern = "*") {
        AutoLock am(mutex);
        checkConnectedIntern();
        return parseListResponse(commandIntern(sprintf("LSUB %s %s", ImapClient::quoteString(reference),
            ImapClient::quoteString(pattern))), "LSUB");
    }

    #! Selects a mailbox for read-write access
    /** @par Example:
        @code{.py}
hash<ImapMailboxStatus> status = imap.selectMailbox("INBOX");
        @endcode

        @param mailbox the mailbox name

        @return the mailbox state

        @throw IMAP-SERVER-ERROR the mailbox does not exist or cannot be selected
    */
    hash<ImapMailboxStatus> selectMailbox(string mailbox) {
        AutoLock am(mutex);
        return selectIntern(mailbox, False);
    }

    #! Selects a mailbox for read-only access
    /** @param mailbox the mailbox name

        @return the mailbox state

        @throw IMAP-SERVER-ERROR the mailbox does not exist or cannot be selected
    */
    hash<ImapMailboxStatus> examineMailbox(string mailbox) {
        AutoLock am(mutex);
        return selectIntern(mailbox, True);
    }

    #! Returns status information for a mailbox without selecting it
    /** @param mailbox the mailbox name
        @param items the status items to request (ex: \c "MESSAGES", \c "UNSEEN", \c "UIDNEXT",
        \c "UIDVALIDITY", \c "RECENT")

        @return a hash of the requested item names to their values

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    hash<auto> getMailboxStatus(string mailbox, list<string> items = ("MESSAGES", "RECENT", "UNSEEN")) {
        AutoLock am(mutex);
        checkConnectedIntern();
        hash<ImapResponse> resp = commandIntern(sprintf("STATUS %s (%s)",
            ImapClient::quoteString(mailbox), items.join(" ")));

        hash<auto> rv = {};
        foreach list<auto> line in (resp.untagged) {
            if (line.size() < 4 || line[1].typeCode() != NT_STRING || line[1].upr() != "STATUS") {
                continue;
            }
            auto items_list = line[3];
            if (items_list.typeCode() != NT_LIST) {
                continue;
            }
            for (int i = 0; (i + 1) < items_list.size(); i += 2) {
                rv{items_list[i].toString().upr()} = items_list[i + 1];
            }
        }
        return rv;
    }

    #! Creates a mailbox
    /** @param mailbox the mailbox name

        @throw IMAP-SERVER-ERROR the mailbox could not be created
    */
    createMailbox(string mailbox) {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern(sprintf("CREATE %s", ImapClient::quoteString(mailbox)));
    }

    #! Deletes a mailbox
    /** @param mailbox the mailbox name

        @throw IMAP-SERVER-ERROR the mailbox could not be deleted
    */
    deleteMailbox(string mailbox) {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern(sprintf("DELETE %s", ImapClient::quoteString(mailbox)));
    }

    #! Renames a mailbox
    /** @param old_name the current mailbox name
        @param new_name the new mailbox name

        @throw IMAP-SERVER-ERROR the mailbox could not be renamed
    */
    renameMailbox(string old_name, string new_name) {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern(sprintf("RENAME %s %s", ImapClient::quoteString(old_name),
            ImapClient::quoteString(new_name)));
    }

    #! Subscribes to a mailbox
    /** @param mailbox the mailbox name

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    subscribe(string mailbox) {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern(sprintf("SUBSCRIBE %s", ImapClient::quoteString(mailbox)));
    }

    #! Unsubscribes from a mailbox
    /** @param mailbox the mailbox name

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    unsubscribe(string mailbox) {
        AutoLock am(mutex);
        checkConnectedIntern();
        commandIntern(sprintf("UNSUBSCRIBE %s", ImapClient::quoteString(mailbox)));
    }

    #! Searches the selected mailbox and returns matching message sequence numbers
    /** @par Example:
        @code{.py}
list<int> nums = imap.search("UNSEEN SINCE 1-Jan-2026");
        @endcode

        @param criteria the IMAP search criteria
        @param charset an optional charset for the criteria

        @return the matching message sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server rejected the search criteria
    */
    list<int> search(string criteria, *string charset) {
        AutoLock am(mutex);
        return searchIntern(criteria, charset, False);
    }

    #! Searches the selected mailbox and returns matching UIDs
    /** @par Example:
        @code{.py}
list<int> uids = imap.uidSearch("UNSEEN FROM \"boss@example.com\"");
        @endcode

        @param criteria the IMAP search criteria
        @param charset an optional charset for the criteria

        @return the matching message UIDs

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server rejected the search criteria
    */
    list<int> uidSearch(string criteria, *string charset) {
        AutoLock am(mutex);
        return searchIntern(criteria, charset, True);
    }

    #! Fetches message data from the selected mailbox
    /** @par Example:
        @code{.py}
hash<string, hash<ImapMessageInfo>> info = imap.fetch("1:*", ("UID", "FLAGS", "ENVELOPE"));
        @endcode

        @param set the message set (ex: \c "1", \c "1:10", \c "1,3,5", \c "1:*")
        @param items the data items to fetch (ex: \c "UID", \c "FLAGS", \c "ENVELOPE",
        \c "RFC822.SIZE", \c "INTERNALDATE", \c "BODY.PEEK[]")
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @return the fetched messages keyed by UID when available, otherwise by sequence number

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    hash<string, hash<ImapMessageInfo>> fetch(string set, list<string> items, bool uid = True) {
        AutoLock am(mutex);
        return fetchIntern(set, items, uid);
    }

    #! Retrieves a complete message by UID
    /** @par Example:
        @code{.py}
MailMessage::Message msg = imap.getMessage(uid);
        @endcode

        @param uid the message UID

        @return the parsed message

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-MESSAGE-NOT-FOUND no message with the given UID was returned
        @throw IMAP-SERVER-ERROR the server returned an error response

        @note \c BODY.PEEK is used, so retrieving a message does not set the \c "\\Seen" flag; use
        @ref markSeen() to set it explicitly
    */
    MailMessage::Message getMessage(int uid) {
        AutoLock am(mutex);
        hash<string, hash<ImapMessageInfo>> info = fetchIntern(string(uid), ("BODY.PEEK[]",), True);
        *hash<ImapMessageInfo> msg = info.firstValue();
        *binary raw = msg.body."BODY[]";
        if (!exists raw) {
            throw "IMAP-MESSAGE-NOT-FOUND", sprintf("no message body was returned for UID %d in mailbox "
                "%y", uid, selected.mailbox);
        }
        return new MailMessage::Message(binary_to_string(raw, ProtocolEncoding));
    }

    #! Retrieves multiple complete messages by UID
    /** @param uids the message UIDs

        @return the parsed messages keyed by UID as a string

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    hash<string, MailMessage::Message> getMessages(list<int> uids) {
        if (!uids) {
            return {};
        }
        AutoLock am(mutex);
        hash<string, hash<ImapMessageInfo>> info = fetchIntern(
            (map string($1), uids).join(","), ("BODY.PEEK[]",), True);

        hash<string, MailMessage::Message> rv = {};
        foreach string key in (keys info) {
            *binary raw = info{key}.body."BODY[]";
            if (exists raw) {
                rv{key} = new MailMessage::Message(binary_to_string(raw, ProtocolEncoding));
            }
        }
        return rv;
    }

    #! Retrieves the envelope of a message by UID
    /** @param uid the message UID

        @return the parsed envelope, or @ref nothing if the server returned none

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    *hash<ImapEnvelopeInfo> getEnvelope(int uid) {
        AutoLock am(mutex);
        hash<string, hash<ImapMessageInfo>> info = fetchIntern(string(uid), ("ENVELOPE",), True);
        return info.firstValue().envelope;
    }

    #! Retrieves a single MIME part of a message by UID
    /** @par Example:
        @code{.py}
# retrieve just the second MIME part rather than the whole message
binary attachment = imap.getBodyPart(uid, "2");
        @endcode

        @param uid the message UID
        @param part the MIME part specifier (ex: \c "1", \c "2.1", \c "HEADER", \c "TEXT")

        @return the raw part content exactly as sent by the server

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-MESSAGE-NOT-FOUND the requested part was not returned
        @throw IMAP-SERVER-ERROR the server returned an error response

        @note this retrieves one part without downloading the whole message, which is how an attachment
        can be fetched cheaply from a large message
    */
    binary getBodyPart(int uid, string part) {
        AutoLock am(mutex);
        hash<string, hash<ImapMessageInfo>> info = fetchIntern(string(uid),
            (sprintf("BODY.PEEK[%s]", part),), True);
        *hash<ImapMessageInfo> msg = info.firstValue();
        string key = sprintf("BODY[%s]", part);
        *binary raw = msg.body{key};
        if (!exists raw) {
            throw "IMAP-MESSAGE-NOT-FOUND", sprintf("part %y of UID %d was not returned by the server; "
                "returned sections: %y", part, msg.body ? (keys msg.body) : ());
        }
        return raw;
    }

    #! Replaces the flags on the given messages
    /** @param set the message set
        @param flags the flags to set (ex: \c "\\Seen", \c "\\Flagged")
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    setFlags(string set, list<string> flags, bool uid = True) {
        AutoLock am(mutex);
        storeIntern(set, "FLAGS", flags, uid);
    }

    #! Adds flags to the given messages
    /** @param set the message set
        @param flags the flags to add
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    addFlags(string set, list<string> flags, bool uid = True) {
        AutoLock am(mutex);
        storeIntern(set, "+FLAGS", flags, uid);
    }

    #! Removes flags from the given messages
    /** @param set the message set
        @param flags the flags to remove
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    removeFlags(string set, list<string> flags, bool uid = True) {
        AutoLock am(mutex);
        storeIntern(set, "-FLAGS", flags, uid);
    }

    #! Marks a message as seen
    /** @param uid the message UID

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    markSeen(int uid) {
        addFlags(string(uid), ("\\Seen",), True);
    }

    #! Marks a message as deleted
    /** @param uid the message UID

        @note the message is not removed until @ref expunge() is called

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    markDeleted(int uid) {
        addFlags(string(uid), ("\\Deleted",), True);
    }

    #! Permanently removes all messages flagged \c "\\Deleted" from the selected mailbox
    /** @return the sequence numbers reported as expunged

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    list<int> expunge() {
        AutoLock am(mutex);
        checkSelectedIntern();
        hash<ImapResponse> resp = commandIntern("EXPUNGE");

        list<int> rv = ();
        foreach list<auto> line in (resp.untagged) {
            if (line.size() >= 3 && line[1].typeCode() == NT_INT && line[2].typeCode() == NT_STRING
                && line[2].upr() == "EXPUNGE") {
                rv += line[1];
            }
        }
        return rv;
    }

    #! Copies messages to another mailbox
    /** @param set the message set
        @param mailbox the destination mailbox
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    copyMessages(string set, string mailbox, bool uid = True) {
        AutoLock am(mutex);
        checkSelectedIntern();
        commandIntern(sprintf("%sCOPY %s %s", uid ? "UID " : "", set,
            ImapClient::quoteString(mailbox)));
    }

    #! Moves messages to another mailbox
    /** Uses the \c MOVE command (<a href="https://datatracker.ietf.org/doc/html/rfc6851">RFC 6851</a>)
        when the server advertises it. Servers without \c MOVE are handled with the equivalent
        \c COPY + \c STORE \c "\\Deleted" + \c EXPUNGE sequence; when \c UIDPLUS is also unavailable the
        fallback uses a plain \c EXPUNGE, which removes every message already flagged \c "\\Deleted" in
        the mailbox, not only the ones moved.

        @param set the message set
        @param mailbox the destination mailbox
        @param uid if @ref True, \a set contains UIDs rather than sequence numbers

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    moveMessages(string set, string mailbox, bool uid = True) {
        AutoLock am(mutex);
        checkSelectedIntern();

        if (capabilities.MOVE) {
            commandIntern(sprintf("%sMOVE %s %s", uid ? "UID " : "", set,
                ImapClient::quoteString(mailbox)));
            return;
        }

        logDbg("server does not support MOVE; using COPY + STORE + EXPUNGE");
        commandIntern(sprintf("%sCOPY %s %s", uid ? "UID " : "", set, ImapClient::quoteString(mailbox)));
        commandIntern(sprintf("%sSTORE %s +FLAGS (\\Deleted)", uid ? "UID " : "", set));
        if (uid && capabilities.UIDPLUS) {
            commandIntern(sprintf("UID EXPUNGE %s", set));
        } else {
            commandIntern("EXPUNGE");
        }
    }

    #! Appends a message to a mailbox
    /** @par Example:
        @code{.py}
imap.appendMessage("Sent", msg, ("\\Seen",));
        @endcode

        @param mailbox the destination mailbox
        @param message the message to append
        @param flags optional flags to set on the appended message
        @param internal_date optional server-side arrival time to record

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    appendMessage(string mailbox, MailMessage::Message message, *list<string> flags,
            *date internal_date) {
        AutoLock am(mutex);
        checkConnectedIntern();
        # the message is stored as it is, so it is serialized without SMTP transparency: an SMTP server removes the
        # "." added at the start of a line, but a mailbox does not
        appendIntern(mailbox, binary(message.serializeRaw()), flags, internal_date);
    }

    #! Appends a raw RFC 822 message to a mailbox
    /** @param mailbox the destination mailbox
        @param message the serialized message
        @param flags optional flags to set on the appended message
        @param internal_date optional server-side arrival time to record

        @throw IMAP-SERVER-ERROR the server returned an error response
    */
    appendRawMessage(string mailbox, binary message, *list<string> flags, *date internal_date) {
        AutoLock am(mutex);
        checkConnectedIntern();
        appendIntern(mailbox, message, flags, internal_date);
    }

    #! Enters the \c IDLE state so the server can report mailbox changes as they happen
    /** @par Example:
        @code{.py}
imap.selectMailbox("INBOX");
imap.startIdle();
on_exit imap.stopIdle();
while (True) {
    *hash<ImapIdleEvent> event = imap.waitForIdleEvent(5m);
    if (event && event.type == "EXISTS") {
        printf("mailbox now holds %d messages\n", event.number);
    }
}
        @endcode

        \c IDLE (<a href="https://datatracker.ietf.org/doc/html/rfc2177">RFC 2177</a>) replaces polling: the
        server pushes updates as they occur, so new mail is seen immediately instead of on the next poll.

        @throw IMAP-NOT-SELECTED no mailbox is selected
        @throw IMAP-NOT-SUPPORTED the server does not advertise the \c IDLE capability
        @throw IMAP-IDLE-ERROR the server refused to enter the \c IDLE state

        @note while idling, no other command may be sent on the connection; call @ref stopIdle() first
    */
    startIdle() {
        AutoLock am(mutex);
        startIdleIntern();
    }

    #! Waits for the next unsolicited mailbox update
    /** @param to the maximum time to wait; capped at the time remaining in the current \c IDLE window

        @return the update, or @ref nothing if none arrived before the timeout expired

        @throw IMAP-NOT-IDLING @ref startIdle() has not been called

        @note
        - when the \c IDLE window set by @ref MaxIdleDuration expires, the session is transparently
          re-issued and @ref nothing is returned, so a caller looping on this method keeps working
          indefinitely without having to track the window itself
        - the server may send updates that are not mailbox changes (ex: \c "* OK Still here"); these are
          returned with their own type so the caller can decide what to do with them
    */
    *hash<ImapIdleEvent> waitForIdleEvent(timeout to = 5m) {
        AutoLock am(mutex);
        if (!idle_tag.val()) {
            throw "IMAP-NOT-IDLING", "the connection is not in the IDLE state; call "
                "ImapClient::startIdle() first";
        }

        # never wait past the end of the IDLE window; RFC 2177 requires it to be re-issued
        int remaining_us = MaxIdleDuration.durationMicroseconds()
            - (clock_getmicros_monotonic() - idle_started_us);
        if (remaining_us <= 0) {
            refreshIdleIntern();
            return;
        }
        int wait_ms = to;
        if (wait_ms > (remaining_us / 1000)) {
            wait_ms = remaining_us / 1000;
        }

        *string line = waitIdleLineIntern(wait_ms);
        if (!exists line) {
            if ((clock_getmicros_monotonic() - idle_started_us)
                >= MaxIdleDuration.durationMicroseconds()) {
                refreshIdleIntern();
            }
            return;
        }
        return ImapClient::parseIdleLine(line);
    }

    #! Leaves the \c IDLE state
    /** @return any updates the server reported while terminating the session

        @note it is not an error to call this when not idling
    */
    list<hash<ImapIdleEvent>> stopIdle() {
        AutoLock am(mutex);
        return stopIdleIntern();
    }

    #! Returns True if the connection is in the \c IDLE state
    bool isIdling() {
        AutoLock am(mutex);
        return idle_tag.val() ? True : False;
    }

    #! Parses an unsolicited line received while idling
    /** @param line the raw line without its trailing CRLF

        @return the parsed update
    */
    static hash<ImapIdleEvent> parseIdleLine(string line) {
        list<auto> values = ImapResponseParser::parseTokens(line);
        hash<ImapIdleEvent> rv(<ImapIdleEvent>{"line": line, "values": values});

        # untagged updates take either "* <n> <TYPE>" or "* <TYPE> ..." form
        if (values.size() >= 3 && values[1].typeCode() == NT_INT
            && values[2].typeCode() == NT_STRING) {
            rv.number = values[1];
            rv.type = values[2].upr();
        } else if (values.size() >= 2 && values[1].typeCode() == NT_STRING) {
            rv.type = values[1].upr();
        } else {
            rv.type = "UNKNOWN";
        }
        return rv;
    }

    #! Runs an arbitrary IMAP command on the connection and returns the parsed response
    /** Provided as an escape hatch for commands this class does not model directly.

        @param command the command text without the tag or trailing CRLF

        @return the parsed response

        @throw IMAP-SERVER-ERROR the server returned a \c NO or \c BAD completion, or the command contains a NUL,
        CR or LF character, which would end the command line and start another command
    */
    hash<ImapResponse> sendCommand(string command) {
        AutoLock am(mutex);
        checkConnectedIntern();
        return commandIntern(command);
    }

    #! Builds the SASL setup implied by a connection info hash
    /** @param info a connection info hash as returned by @ref getInfo()

        @return the authentication setup used to drive the poll operation pipelines

        @throw IMAP-CONFIG-ERROR a bearer mechanism was forced without a token, or
        @ref AuthMechanismPlain was forced with a token, or a credential cannot be sent as it is (see
        @ref checkCredentials())

        @note a \c "=" or \c "," in the user name is written as \c "=3D" or \c "=2C" in the \c OAUTHBEARER GS2
        header, as RFC 7628 and RFC 5801 require, since \c "," ends the authorization identity
    */
    static hash<ImapAuthInfo> getAuthInfo(hash<auto> info) {
        hash<ImapAuthInfo> rv();
        ImapClient::checkCredentials(info.user, info.pass, info.token, "IMAP-CONFIG-ERROR");

        string mech = info.auth_mechanism ?? AuthMechanismAuto;
        bool wants_bearer = mech == AuthMechanismXoauth2 || mech == AuthMechanismOauthBearer;

        if (wants_bearer && !info.token.val()) {
            throw "IMAP-CONFIG-ERROR", sprintf("auth_mechanism %y requires an OAuth2 bearer token, but "
                "none is set for the connection", mech);
        }
        if (mech == AuthMechanismPlain && info.token.val()) {
            throw "IMAP-CONFIG-ERROR", sprintf("auth_mechanism %y cannot be used with an OAuth2 bearer "
                "token", mech);
        }

        if (!info.user.val()) {
            return rv;
        }

        if (info.token.val()) {
            rv.do_auth = True;
            rv.use_bearer = True;
            rv.mechanism = mech == AuthMechanismAuto ? AuthMechanismXoauth2 : mech;

            string xoauth2 = sprintf("user=%s%sauth=Bearer %s%s%s", info.user, CtrlA, info.token, CtrlA,
                CtrlA).toBase64();
            # "=" and "," in the authorization identity are written as "=3D" and "=2C" (RFC 5801 section 4),
            # since "," ends it
            string saslname = replace(replace(info.user, "=", "=3D"), ",", "=2C");
            (*string host, *string port) = ImapClient::splitTarget(info.target);
            string oauthbearer = sprintf("n,a=%s,%shost=%s%sport=%s%sauth=Bearer %s%s%s", saslname,
                CtrlA, host, CtrlA, port, CtrlA, info.token, CtrlA, CtrlA).toBase64();

            if (mech == AuthMechanismXoauth2) {
                # forced: use the same payload whichever way the capability check goes
                rv.xoauth2_ir = rv.oauthbearer_ir = xoauth2;
            } else if (mech == AuthMechanismOauthBearer) {
                rv.xoauth2_ir = rv.oauthbearer_ir = oauthbearer;
            } else {
                rv.xoauth2_ir = xoauth2;
                rv.oauthbearer_ir = oauthbearer;
            }
            rv.bearer_ir = mech == AuthMechanismOauthBearer ? oauthbearer : xoauth2;
            return rv;
        }

        if (info.pass.val()) {
            rv.do_auth = True;
            rv.mechanism = AuthMechanismPlain;
            rv.plain_ir = make_base64_string(binary() + <00> + binary(info.user) + <00>
                + binary(info.pass));
            rv.login_args = sprintf("%s %s", ImapClient::quoteString(info.user),
                ImapClient::quoteString(info.pass));
        }
        return rv;
    }

    #! Extracts the capabilities from a raw \c CAPABILITY response
    /** @param raw the raw response

        @return a hash of capability names in upper case to @ref True
    */
    static hash<string, bool> parseCapabilities(binary raw) {
        hash<string, bool> caps = {};
        # the tag is irrelevant here: every line is treated as data and scanned for a CAPABILITY token
        hash<ImapResponse> resp = ImapResponseParser::parse(raw, "no-tag");
        foreach list<auto> line in (resp.untagged) {
            ImapClient::collectCapabilities(line, \caps);
        }
        return caps;
    }

    #! Raises an exception if a credential cannot be sent to the server as it is
    /** The user name and password are written to the \c LOGIN command as quoted strings and to the
        \c AUTHENTICATE \c PLAIN message, where a NUL character separates the fields, so they cannot contain a
        NUL, CR or LF character; the user name and token of a bearer-token login cannot contain a NUL or \c ^A
        (\c "\x01") character either, since \c ^A ends a field of the \c XOAUTH2 and \c OAUTHBEARER messages.
        The password and the token are not shown in the exception.

        @param user the user name
        @param pass the password, if any
        @param token the OAuth2 bearer token, if any
        @param err the error code of the exception to raise

        @throw err the user name, the password or the token contains a character that cannot be sent

        @since %ImapClient 1.0
    */
    static checkCredentials(*string user, *string pass, *string token, string err) {
        if (exists user) {
            check_line_text(user, "IMAP user name", err);
        }
        if (exists pass) {
            check_line_text(pass, "IMAP password", err, True);
        }
        if (token.val()) {
            if (user =~ /\x01/) {
                throw err, "the IMAP user name for a bearer-token login contains a ^A character, which would end its "
                    "field of the SASL message";
            }
            if (token =~ /[\x00\x01]/) {
                throw err, "the OAuth2 bearer token contains a NUL or ^A character, which would end its field of the "
                    "SASL message";
            }
        }
    }

    #! Quotes a string for use as an IMAP argument
    /** @param str the string to quote

        @return the quoted string with backslashes and double quotes escaped

        @throw IMAP-SERVER-ERROR the string contains a NUL, CR or LF character, which cannot be in a quoted string
        (<a href="https://datatracker.ietf.org/doc/html/rfc3501#section-4.3">RFC 3501 section 4.3</a>) and would
        end the command line and start another command
    */
    static string quoteString(string str) {
        check_line_text(str, "IMAP quoted string", "IMAP-SERVER-ERROR");
        string rv = str;
        rv =~ s/\\/\\\\/g;
        rv =~ s/"/\\"/g;
        return sprintf("\"%s\"", rv);
    }

    #! Formats a date as an IMAP \c INTERNALDATE value
    /** @param d the date to format

        @return the formatted date (ex: \c "17-Jul-1996 02:44:25 -0700")
    */
    static string formatInternalDate(date d) {
        return format_date("DD-Mon-YYYY HH:mm:SS ", d) + ImapClient::formatUtcOffset(d);
    }

    #! Splits a \c "host:port" connection target into its parts
    /** @param target the connection target string

        @return a list of the host and the port as a string; the port is an empty string for targets
        without one
    */
    static list<string> splitTarget(string target) {
        int pos = target.rfind(":");
        if (pos < 0) {
            return (target, "");
        }
        return (target.substr(0, pos), target.substr(pos + 1));
    }

    #! @cond nodoc
    # Formats the UTC offset of a date as +HHMM / -HHMM
    private static string formatUtcOffset(date d) {
        int secs = d.getUtcOffset();
        string sign = secs < 0 ? "-" : "+";
        int abs_secs = secs < 0 ? -secs : secs;
        return sprintf("%s%02d%02d", sign, abs_secs / 3600, (abs_secs % 3600) / 60);
    }

    # Collects capability tokens from a parsed response line
    private static collectCapabilities(list<auto> values, reference<hash<string, bool>> caps) {
        int idx = -1;
        foreach auto v in (values) {
            if (v.typeCode() == NT_LIST) {
                ImapClient::collectCapabilities(v, \caps);
            } else if (idx < 0 && v.typeCode() == NT_STRING && v.upr() == "CAPABILITY") {
                idx = $#;
            }
        }
        if (idx < 0) {
            return;
        }
        for (int i = idx + 1; i < values.size(); ++i) {
            if (values[i].typeCode() == NT_STRING) {
                caps{values[i].upr()} = True;
            }
        }
    }

    private log(string msg, ...) {
        if (logger) {
            logArgs(LoggerLevel::INFO, "ImapClient: " + msg, argv);
        }
    }

    private logDbg(string msg, ...) {
        if (logger) {
            msg = vsprintf(msg, argv);
            trim msg;
            if (msg.size() > MaxDebugLine) {
                splice msg, MaxDebugLine;
                msg += "...";
            }
            logArgs(LoggerLevel::DEBUG, "%s", "ImapClient: " + msg);
        }
    }

    # Returns the next command tag
    private string nextTag() {
        return sprintf("t%d", ++tag_counter);
    }

    # Connects and authenticates if not already connected
    private checkConnectedIntern() {
        if (!sock.isOpen()) {
            connectIntern();
        }
    }

    # Throws unless a mailbox is selected
    private checkSelectedIntern() {
        checkConnectedIntern();
        if (!selected) {
            throw "IMAP-NOT-SELECTED", "no mailbox is selected; call ImapClient::selectMailbox() or "
                "ImapClient::examineMailbox() first";
        }
    }

    private connectIntern() {
        try {
            ImapPingPollOperation op(self, sock, False);
            execPollOperation(op, sprintf("imap-connect:%s", connectMsg()), connectTimeout);
            capabilities = op.getCapabilities();
            selected = NOTHING;
            idle_tag = NOTHING;
            idle_started_us = 0;
            logDbg("connected to %y; capabilities: %y", connectMsg(), keys capabilities);
            if (client_id) {
                sendClientIdIntern();
            }
        } catch (hash<ExceptionInfo> ex) {
            sock.close();
            rethrow;
        }
    }

    # Sends the RFC 2971 ID command; failures are not fatal since ID is optional
    private sendClientIdIntern() {
        if (!capabilities.ID) {
            logDbg("server does not advertise the ID capability; not sending client identification");
            return;
        }
        list<string> parts = ();
        foreach string k in (keys client_id) {
            parts += ImapClient::quoteString(k);
            parts += ImapClient::quoteString(client_id{k});
        }
        try {
            commandIntern(sprintf("ID (%s)", parts.join(" ")));
        } catch (hash<ExceptionInfo> ex) {
            logDbg("ID command failed: %s", log_get_masked_exception_summary(ex));
        }
    }

    private disconnectIntern() {
        if (sock.isOpen()) {
            if (idle_tag.val()) {
                try {
                    stopIdleIntern();
                } catch (hash<ExceptionInfo> ex) {
                    logDbg("leaving the IDLE state failed: %s", log_get_masked_exception_summary(ex));
                    idle_tag = NOTHING;
                }
            }
            try {
                commandIntern("LOGOUT");
            } catch (hash<ExceptionInfo> ex) {
                logDbg("LOGOUT failed: %s", log_get_masked_exception_summary(ex));
            }
            sock.close();
        }
        capabilities = NOTHING;
        selected = NOTHING;
        idle_tag = NOTHING;
        idle_started_us = 0;
        idle_read = NOTHING;
        idle_queue = NOTHING;
    }

    # Runs one command on the open socket and returns the parsed response
    private hash<ImapResponse> commandIntern(string command) {
        if (idle_tag.val()) {
            throw "IMAP-IDLING", sprintf("cannot send %y while the connection is in the IDLE state; "
                "call ImapClient::stopIdle() first", (command =~ x/^(\S+)/)[0]);
        }
        string tag = nextTag();
        ImapCommandPollOperation op(sock, tag, command, max_response_size);
        execPollOperation(op, sprintf("imap-command:%s:%s", connectMsg(), command));
        return op.getResponse();
    }

    private hash<ImapMailboxStatus> selectIntern(string mailbox, bool read_only) {
        checkConnectedIntern();
        hash<ImapResponse> resp = commandIntern(sprintf("%s %s", read_only ? "EXAMINE" : "SELECT",
            ImapClient::quoteString(mailbox)));

        hash<ImapMailboxStatus> status(<ImapMailboxStatus>{
            "mailbox": mailbox,
            "read_only": read_only,
        });

        foreach list<auto> line in (resp.untagged) {
            if (line.size() < 2) {
                continue;
            }
            # "* <n> EXISTS" / "* <n> RECENT"
            if (line.size() >= 3 && line[1].typeCode() == NT_INT && line[2].typeCode() == NT_STRING) {
                switch (line[2].upr()) {
                    case "EXISTS": status.message_count = line[1]; break;
                    case "RECENT": status.recent = line[1]; break;
                }
                continue;
            }
            if (line[1].typeCode() != NT_STRING) {
                continue;
            }
            # "* FLAGS (...)"
            if (line[1].upr() == "FLAGS" && line.size() >= 3 && line[2].typeCode() == NT_LIST) {
                status.flags = map $1.toString(), line[2];
                continue;
            }
            # "* OK [<code> ...] text"
            if (line[1].upr() == "OK" && line.size() >= 3 && line[2].typeCode() == NT_LIST) {
                ImapClient::applyStatusCode(line[2], \status);
            }
        }

        if (resp.code) {
            ImapClient::applyStatusCode(resp.code, \status);
        }

        selected = status;
        return status;
    }

    # Applies a bracketed response code to a mailbox status
    private static applyStatusCode(list<auto> code, reference<hash<ImapMailboxStatus>> status) {
        if (!code || code[0].typeCode() != NT_STRING) {
            return;
        }
        switch (code[0].upr()) {
            case "UIDVALIDITY":
                if (code.size() >= 2 && code[1].typeCode() == NT_INT) {
                    status.uidvalidity = code[1];
                }
                break;
            case "UIDNEXT":
                if (code.size() >= 2 && code[1].typeCode() == NT_INT) {
                    status.uidnext = code[1];
                }
                break;
            case "UNSEEN":
                if (code.size() >= 2 && code[1].typeCode() == NT_INT) {
                    status.unseen = code[1];
                }
                break;
            case "PERMANENTFLAGS":
                if (code.size() >= 2 && code[1].typeCode() == NT_LIST) {
                    status.permanent_flags = map $1.toString(), code[1];
                }
                break;
            case "READ-ONLY":
                status.read_only = True;
                break;
            case "READ-WRITE":
                status.read_only = False;
                break;
        }
    }

    private list<hash<ImapMailboxInfo>> parseListResponse(hash<ImapResponse> resp, string verb) {
        list<hash<ImapMailboxInfo>> rv = ();
        foreach list<auto> line in (resp.untagged) {
            if (line.size() < 5 || line[1].typeCode() != NT_STRING || line[1].upr() != verb) {
                continue;
            }
            rv += <ImapMailboxInfo>{
                "flags": line[2].typeCode() == NT_LIST ? (map $1.toString(), line[2]) : (),
                "delimiter": exists line[3] ? line[3].toString() : "",
                "name": line[4].toString(),
            };
        }
        return rv;
    }

    private list<int> searchIntern(string criteria, *string charset, bool uid) {
        checkSelectedIntern();
        string cmd = sprintf("%sSEARCH ", uid ? "UID " : "");
        if (charset.val()) {
            cmd += sprintf("CHARSET %s ", charset);
        }
        cmd += criteria;

        hash<ImapResponse> resp = commandIntern(cmd);
        list<int> rv = ();
        foreach list<auto> line in (resp.untagged) {
            if (line.size() < 2 || line[1].typeCode() != NT_STRING || line[1].upr() != "SEARCH") {
                continue;
            }
            for (int i = 2; i < line.size(); ++i) {
                if (line[i].typeCode() == NT_INT) {
                    rv += line[i];
                }
            }
        }
        return rv;
    }

    private hash<string, hash<ImapMessageInfo>> fetchIntern(string set, list<string> items, bool uid) {
        checkSelectedIntern();
        # UID must be requested explicitly for UID FETCH results to be keyed reliably
        list<string> req = items;
        if (uid && !(select req, $1.upr() == "UID")) {
            req = ("UID",) + req;
        }
        hash<ImapResponse> resp = commandIntern(sprintf("%sFETCH %s (%s)", uid ? "UID " : "", set,
            req.join(" ")));

        hash<string, hash<ImapMessageInfo>> rv = {};
        foreach list<auto> line in (resp.untagged) {
            if (line.size() < 4 || line[1].typeCode() != NT_INT || line[2].typeCode() != NT_STRING
                || line[2].upr() != "FETCH" || line[3].typeCode() != NT_LIST) {
                continue;
            }
            hash<ImapMessageInfo> info = ImapClient::parseFetchItems(line[1], line[3]);
            rv{string(info.uid ?? info.seqnum)} = info;
        }
        return rv;
    }

    # Parses a FETCH item list into typed message information
    private static hash<ImapMessageInfo> parseFetchItems(int seqnum, list<auto> items) {
        hash<ImapMessageInfo> info(<ImapMessageInfo>{"seqnum": seqnum});

        for (int i = 0; i < items.size(); ++i) {
            if (items[i].typeCode() != NT_STRING) {
                continue;
            }
            string name = items[i].upr();
            auto value = (i + 1) < items.size() ? items[i + 1] : NOTHING;

            # RFC822.SIZE is an integer, not content, so it must not be caught by the /^RFC822/
            # family here; it is handled with the other scalar items below
            if (name =~ /^BODY(\.PEEK)?\[/ || name == "RFC822" || name == "RFC822.HEADER"
                || name == "RFC822.TEXT") {
                # section data: normalize the key and index the payload by section
                switch (name) {
                    case "RFC822": name = "BODY[]"; break;
                    case "RFC822.HEADER": name = "BODY[HEADER]"; break;
                    case "RFC822.TEXT": name = "BODY[TEXT]"; break;
                    default: name =~ s/\.PEEK//; break;
                }
                if (exists value) {
                    info.body{name} = (value.typeCode() == NT_BINARY)
                        ? value
                        : binary(value.toString());
                }
                ++i;
                continue;
            }

            switch (name) {
                case "UID":
                    if (value.typeCode() == NT_INT) {
                        info.uid = value;
                    }
                    ++i;
                    break;
                case "FLAGS":
                    if (value.typeCode() == NT_LIST) {
                        info.flags = map $1.toString(), value;
                    }
                    ++i;
                    break;
                case "RFC822.SIZE":
                    if (value.typeCode() == NT_INT) {
                        info.size = value;
                    }
                    ++i;
                    break;
                case "INTERNALDATE":
                    info.internal_date = ImapResponseParser::parseInternalDate(
                        (exists value) ? value.toString() : NOTHING);
                    ++i;
                    break;
                case "ENVELOPE":
                    if (value.typeCode() == NT_LIST) {
                        info.envelope = ImapClient::parseEnvelope(value);
                    }
                    ++i;
                    break;
                default:
                    # unknown item: skip its value so parsing stays aligned
                    ++i;
                    break;
            }
        }
        return info;
    }

    # Parses an ENVELOPE list into typed envelope information
    private static hash<ImapEnvelopeInfo> parseEnvelope(list<auto> env) {
        hash<ImapEnvelopeInfo> rv();
        rv.date = ImapResponseParser::parseEnvelopeDate(ImapClient::asText(env[0]));
        rv.subject = ImapClient::asText(env[1]);
        rv.from = ImapClient::parseAddressList(env[2]);
        rv.sender = ImapClient::parseAddressList(env[3]);
        rv.reply_to = ImapClient::parseAddressList(env[4]);
        rv.to = ImapClient::parseAddressList(env[5]);
        rv.cc = ImapClient::parseAddressList(env[6]);
        rv.bcc = ImapClient::parseAddressList(env[7]);
        rv.in_reply_to = ImapClient::asText(env[8]);
        rv.message_id = ImapClient::asText(env[9]);
        return rv;
    }

    # Renders a parsed value as text; literals arrive as binary and are decoded byte-preservingly
    private static *string asText(auto v) {
        if (!exists v) {
            return;
        }
        if (v.typeCode() == NT_BINARY) {
            return binary_to_string(v, ProtocolEncoding);
        }
        return v.toString();
    }

    # Parses an ENVELOPE address list
    private static *list<hash<ImapAddressInfo>> parseAddressList(auto addrs) {
        if (!exists addrs || addrs.typeCode() != NT_LIST || !addrs) {
            return;
        }
        list<hash<ImapAddressInfo>> rv = ();
        foreach auto a in (addrs) {
            if (a.typeCode() != NT_LIST) {
                continue;
            }
            hash<ImapAddressInfo> info(<ImapAddressInfo>{
                "name": ImapClient::asText(a[0]),
                "adl": ImapClient::asText(a[1]),
                "mailbox": ImapClient::asText(a[2]),
                "host": ImapClient::asText(a[3]),
            });
            if (info.mailbox.val() && info.host.val()) {
                info.address = sprintf("%s@%s", info.mailbox, info.host);
            }
            rv += info;
        }
        return rv;
    }

    private storeIntern(string set, string item, list<string> flags, bool uid) {
        checkSelectedIntern();
        commandIntern(sprintf("%sSTORE %s %s (%s)", uid ? "UID " : "", set, item, flags.join(" ")));
    }

    private appendIntern(string mailbox, binary message, *list<string> flags, *date internal_date) {
        string tag = nextTag();
        ImapAppendPollOperation op(sock, tag, mailbox, message, flags, internal_date,
            capabilities."LITERAL+" ?? False, max_response_size);
        execPollOperation(op, sprintf("imap-append:%s:%s", connectMsg(), mailbox), connectTimeout);
    }

    private startIdleIntern() {
        checkSelectedIntern();
        if (!capabilities.IDLE) {
            throw "IMAP-NOT-SUPPORTED", sprintf("the server at %y does not advertise the IDLE "
                "capability; poll with ImapClient::uidSearch() instead. Advertised capabilities: %y",
                connectMsg(), keys capabilities);
        }
        if (idle_tag.val()) {
            return;
        }
        string tag = nextTag();
        ImapIdleStartPollOperation op(sock, tag);
        execPollOperation(op, sprintf("imap-idle-start:%s", connectMsg()));
        idle_tag = tag;
        idle_started_us = clock_getmicros_monotonic();
        submitIdleReadIntern();
        logDbg("entered the IDLE state with tag %y", tag);
    }

    # Submits a single-line read that stays pending in the controller between waits
    /** Keeping the read submitted is what makes a wait timeout harmless: giving up on the wait never
        cancels the read, so a line that is only partly on the wire when the caller stops waiting is
        still there when the caller comes back.
    */
    private submitIdleReadIntern() {
        ImapIdleReadPollOperation op(sock);
        idle_read = op;
        idle_queue = NOTHING;

        *hash<SocketPollInfo> pi = op.continuePoll();
        if (!pi) {
            # data was already buffered; the line is available without any I/O wait
            return;
        }
        idle_queue = AsyncIoController::submit(operation_info: <SocketPollOperationInfo>{
            "sock": pi.socket,
            "spop": op,
            "owner": sprintf("imap-idle:%s", connectMsg()),
            "to": MaxIdleDuration.durationMilliseconds(),
        });
    }

    private list<hash<ImapIdleEvent>> stopIdleIntern() {
        if (!idle_tag.val()) {
            return ();
        }
        string tag = idle_tag;
        # clear the state first so a failure here cannot leave the object believing it is idling
        idle_tag = NOTHING;
        idle_started_us = 0;

        list<hash<ImapIdleEvent>> rv = ();
        try {
            # DONE is sent as a send-only operation under its own controller key, so a read that is
            # still pending on this socket keeps ownership of the incoming direction and no buffered
            # data is discarded
            ImapIdleDoneSendPollOperation send_op(sock);
            execPollOperation(send_op, sprintf("imap-idle-done-send:%s", connectMsg()), ioTimeout,
                sprintf("%s-idle-done", sock.uniqueHash()));

            # drain until the tagged completion for the IDLE command
            while (True) {
                *string line = waitIdleLineIntern(ioTimeout);
                if (!exists line) {
                    throw "IMAP-IDLE-ERROR", sprintf("timed out waiting for the tagged completion of "
                        "the IDLE command %y", tag);
                }
                if (line.size() > tag.size() && line.substr(0, tag.size()).lwr() == tag.lwr()
                    && line[tag.size()] == " ") {
                    *string status = (line =~ x/^\S+\s+(\S+)/)[0];
                    if (status.val() && (status.upr() == "NO" || status.upr() == "BAD")) {
                        throw "IMAP-IDLE-ERROR", sprintf("IDLE terminated with an error: %s", line);
                    }
                    break;
                }
                rv += ImapClient::parseIdleLine(line);
            }
        } catch (hash<ExceptionInfo> ex) {
            idle_read = NOTHING;
            idle_queue = NOTHING;
            rethrow;
        }

        idle_read = NOTHING;
        idle_queue = NOTHING;
        logDbg("left the IDLE state; %d update%s reported", rv.size(), rv.size() == 1 ? "" : "s");
        return rv;
    }

    # Waits for the next line on the idling connection; returns NOTHING on timeout
    /** A read is kept in flight for the duration of a wait, so a wait that times out leaves the read —
        and any partly-received line — untouched in the controller. The completed read is consumed here
        and the next one is only submitted when the caller asks for another line, so no read is left
        pending once the caller stops reading.
    */
    private *string waitIdleLineIntern(timeout to) {
        if (!idle_read) {
            submitIdleReadIntern();
        }
        if (!idle_read.goalReached()) {
            if (!idle_queue) {
                return;
            }
            try {
                hash<SocketPollResultInfo> result = idle_queue.get(to);
                if (result.ex) {
                    idle_read = NOTHING;
                    idle_queue = NOTHING;
                    throw result.ex.err, result.ex.desc;
                }
                if (result.canceled) {
                    idle_read = NOTHING;
                    idle_queue = NOTHING;
                    return;
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "QUEUE-TIMEOUT") {
                    idle_read = NOTHING;
                    idle_queue = NOTHING;
                    rethrow;
                }
                # the read stays pending in the controller, so nothing is lost by giving up here
                return;
            }
        }
        string line = idle_read.getLine();
        idle_read = NOTHING;
        idle_queue = NOTHING;
        return line;
    }

    # Re-issues IDLE after the RFC 2177 window expires
    private refreshIdleIntern() {
        logDbg("IDLE window expired after %y; re-issuing", MaxIdleDuration);
        stopIdleIntern();
        startIdleIntern();
    }

    # Executes a poll operation synchronously through the global AsyncIoController
    private execPollOperation(Qore::AbstractPollOperation op, string owner, timeout to = ioTimeout,
            *string key) {
        *hash<SocketPollInfo> pi = op.continuePoll();
        if (!pi) {
            if (!op.goalReached()) {
                throw "ASYNC-IO-ERROR", sprintf("%s operation ended before reaching goal: %s", owner,
                    op.getState());
            }
            return;
        }

        hash<SocketPollOperationInfo> info(<SocketPollOperationInfo>{
            "sock": pi.socket,
            "spop": op,
            "owner": owner,
            "to": to,
        });
        if (key.val()) {
            # a distinct key lets this operation run alongside another on the same socket
            info.key = key;
        }
        hash<SocketPollResultInfo> result = AsyncIoController::exec(operation_info: info);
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
    #! @endcond
}
}
