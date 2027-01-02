# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore FtpConnection class definition

/*  FtpConnection.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! the ConnectionProvider namespace. All classes used in the ConnectionProvider module should be inside this namespace
public namespace ConnectionProvider {
#! class for FTP connections; returns @ref Qore::FtpClient objects
/** supports the following runtime options in getImpl():
    - \c "path": overrides the path component in the URL at runtime
    - \c "path_add": appends the given string to the path component of the URL at runtime

    The \c "ftppoller" data provider subtype polls the connection's server and directory with its login: a \c "url"
    constructor option is accepted only if it names the connection's scheme, host, port and directory (scheme and host
    names are compared without regard to case, a missing port is the default FTP port, and empty and \c "." path
    segments and a trailing \c "/" are ignored) and gives no user name or password other than the connection's, a
    \c "username" or \c "password" constructor option only if it is the connection's, and any other value raises
    \c DATA-PROVIDER-ERROR; a caller that needs to poll another server or directory, or with another login, uses a
    connection to that target; likewise an \c ssl_verify_cert constructor option is accepted only if it is the
    connection's (a string is converted as that of a bool connection option is, see
    @ref connectionprovider_bool_options; a string that is not a boolean value raises \c CONNECTION-OPTION-ERROR)

    The \c ssl_verify_cert connection option sets the verification of the server in \c ftps connections:
    @ref True "True": the certificate chain and the host name of the server are verified; @ref False "False": the
    server is not verified; if it is not set, the process-wide TLS verification mode applies (see
    @ref Qore::set_global_tls_verify_mode() "set_global_tls_verify_mode()"), which verifies the server by default.
    It applies to the clients of get() and getAsync(), to the \c ftps file locations of the connection, and to its
    \c "ftppoller" data provider (<a href="https://github.com/qoretechnologies/qore/issues/8744">issue 8744</a>);
    neither a data provider option nor a \c ssl_verify_cert option of a \c conn:// file location can set another
    verification than the connection's

    The \c ssl_ca_file and \c ssl_ca_cert_data connection options (see
    @ref ConnectionProvider::HttpConnection::ProtocolTrustOptionNames) give the CA certificates that the server is
    verified against in the control and data connections of \c ftps connections, in place of the CA certificates of the
    process; as with the other connections that take them, they turn the verification on unless \c ssl_verify_cert is
    @ref False "False".  They apply to the same clients, file locations and data providers as \c ssl_verify_cert, and a
    data provider option or an option of a \c conn:// file location cannot set other CA certificates than the
    connection's; neither can give \c ssl_ca_file at all, as it names a file of the system
    (<a href="https://github.com/qoretechnologies/qore/issues/10227">issue 10227</a>)

    The \c max_response_body_size connection option sets the maximum size in bytes of a file or a directory listing
    that the clients of get() and getAsync() receive into memory; larger data raise \c FTP-RESPONSE-BODY-TOO-LARGE.
    0 or no value means no limit.  It also applies to the connection's \c "ftppoller" data provider and to its
    \c conn:// file locations, whose options of the same name cannot set another limit.  Files that are written to a
    stream or to a local file are not limited (<a href="https://github.com/qoretechnologies/qore/issues/10296">issue 10296</a>)

    The path of a \c conn:// file location of this connection cannot contain a \c "\@" character: the FTP location
    handler does not decode percent-encoding, so it could not be escaped, and it could be taken for the end of user
    information; such a location raises \c LOCATION-ERROR
    (<a href="https://github.com/qoretechnologies/qore/issues/8931">issue 8931</a>)
*/
public class FtpConnection inherits AbstractConnectionWithInfo {
    #! The connection's clients connect to a network host (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK;
    }

    public {
        #! Connection entry info
        const hash<ConnectionSchemeInfo> ConnectionScheme = ConnectionProvider::connection_scheme_presentation("ConnectionProvider",
            "FtpConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "FTP connection",
            "short_desc": "A connection to an FTP server",
            "desc": "A connection to an FTP server with the `ftp` or `ftps` (secure, not to be confused with sftp) "
                "protocols",
            "cls": Class::forName("FtpConnection"),
            "schemes": {
                "ftps": True,
                "ftp": True,
            },
            # the options that FtpClient takes (qore#9124, qore#9749, qore#10296), and those of the CA certificates
            # (qore#10227)
            "options": {
                "disable_automatic_pings": HttpConnection::ConnectionScheme.options.disable_automatic_pings,
                "max_response_body_size": <ConnectionOptionInfo>{
                    "display_name": "Maximum response body size",
                    "short_desc": "Sets the maximum size of a file or a listing received into memory",
                    "type": "int",
                    "desc": "The maximum size in bytes of a file or a directory listing that is received into memory; "
                        "if the server sends more, the transfer fails; `0` or no value means no limit",
                },
                "ssl_ca_cert_data": HttpConnection::ConnectionScheme.options.ssl_ca_cert_data,
                "ssl_ca_file": HttpConnection::ConnectionScheme.options.ssl_ca_file,
                "ssl_verify_cert": HttpConnection::ConnectionScheme.options.ssl_verify_cert,
                "timeout": HttpConnection::ConnectionScheme.options.timeout,
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "Sets the password for authentication",
                    "type": "string",
                    "desc": "The password for authentication; only used if no username or password is set in the URL "
                        "and if the `username` option is also used",
                    "sensitive": True,
                },
                "username": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "Sets the username for authentication",
                    "type": "string",
                    "desc": "The username for authentication; only used if no username or password is set in the URL "
                        "and if the `password` option is also used",
                },
            },
        });

        #! Previously accepted HTTP-only options that FtpConnection no longer declares (qore#9749)
        /** Stored FTP connections created before ConnectionProvider 3.16 may carry these options; they are ignored
            with a warning rather than raising \c CONNECTION-OPTION-ERROR so existing stored connections still open.
        */
        const hash<string, bool> LegacyIgnoredHttpOptions = map {$1: True},
            keys ((HttpConnection::ConnectionScheme.options - HttpConnection::NegotiateOptionNames
                - HttpConnection::TrustOptionNames) - ("disable_automatic_pings", "max_response_body_size",
                    "ssl_verify_cert", "timeout", "username", "password"));

        #! Data provider subtypes supported
        const hash<auto> DataProviderSubtypeMap = {
            "ftppoller": {
                "module": "FtpPoller",
                "class": "FtpDelayedPollerDataProvider",
                "option_class": "FtpPollerDataProviderBase",
                "options": "ConstructorOptions",
            },
        };
    }

    private {
        #! The data provider subtype options that name the server, directory and login (qore#7874)
        const SubtypeTargetOptions = ("url", "username", "password");

        #! The connection options that its file locations take, and that a location cannot change (qore#10227)
        const list<string> FileLocationOptions = (
            "max_response_body_size",
            "ssl_ca_cert_data",
            "ssl_ca_file",
            "ssl_verify_cert",
        );

        #! Options of FileLocationOptions that a location cannot give: they name a file of the system
        const list<string> FileLocationSecretOptions = (
            "ssl_ca_file",
        );

        #! The default FTP port
        const DefaultPort = 21;

        #! Data provider subtype info
        static hash<string, *hash<string, hash<DataProviderOptionInfo>>> subtype_info = {};
    }

    private:internal {
        #! Data provider subtype lock
        static Mutex subtype_lck();
    }

    #! creates the FtpConnection object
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
            *LoggerInterface logger)
            : AbstractConnectionWithInfo(name, description, url, attributes, options, logger) {
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! Strips previously accepted HTTP-only options with a warning so stored FTP connections still open (qore#9749)
    /** When the connection has no logger and terminal I/O is allowed, the warning is written to \c stderr on each
        construction of the connection.
    */
    private hash<auto> validateOptions(hash<auto> options, bool check_required = True) {
        list<string> ignored = select keys options, LegacyIgnoredHttpOptions.$1;
        if (ignored) {
            options -= ignored;
            string msg = sprintf("Connection %s (type %y): ignoring deprecated HTTP option%s %s that FTP "
                "connections do not use", DataProvider::AbstractDataProvider::getErrorName(name),
                ConnectionScheme.display_name, ignored.size() == 1 ? "" : "s",
                DataProvider::AbstractDataProvider::getErrorNames(ignored));
            if (logger) {
                logger.warn("%s", msg);
            } else if (SandboxManager::isTerminalIoAllowed()) {
                stderr.printf("WARNING: %s\n", msg);
            }
        }
        return AbstractConnectionWithInfo::validateOptions(options, check_required);
    }

    #! creates the FtpConnection object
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
        AbstractConnection::checkCaFileOption(opts.ssl_ca_file);
    }

    #! returns \c "ftp"
    string getType() {
        return "ftp";
    }

    #! returns runtime options
    /** return a hash with the following keys reflecting support for the corresponding runtime options in getImpl():
        - \c "path": overrides the path component in the URL at runtime
        - \c "path_add": appends the given string to the path component of the URL at runtime
    */
    *hash<auto> getRuntimeOptions() {
        return {
            "path": True,
            "path_add": True,
        };
    }

    #! returns an FtpClientDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return an FtpClientDataProvider object for this connection

        @see hasDataProvider()
    */
    DataProvider::AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # to avoid circular dependencies, this object loads the FtpDataProvider and creates the data provider
        # object dynamically
        # the data provider is created from the connection's members and its constructor options: for restricted code
        # that was lent the connection, from its creator's members, and with options that cannot change the target
        # (qore#7327)
        getLentDataProviderSource(constructor_options);
        load_module("FtpClientDataProvider");
        return create_object("FtpClientDataProvider", get());
    }

    #! returns @ref True, as the connection returns a data provider with the \c getDataProvider() method
    /** @return @ref True, as the connection returns a data provider with the \c getDataProvider() method

        @see @ref getDataProvider()
    */
    bool hasDataProvider() {
        return True;
    }

    #! returns a data provider object for the connection and subtype passed as an argument
    /** @param subtype the subtype of data provider supported, in case the connection can return multiple data
        providers
        @param constructor_options any additional constructor options required by the data provider

        @return a data provider object for the connection and subtype passed as an argument, which uses the
        connection's URL and login

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw DATA-PROVIDER-ERROR this object does not support the data provider API or the given subtype is not
        valid; the \c "url", \c "username" or \c "password" constructor option names another server, directory or
        login than the connection's; the \c "ssl_verify_cert", \c "ssl_ca_cert_data" or
        \c "max_response_body_size" constructor option is not the connection's; the \c "ssl_ca_file" constructor
        option is given
        @throw CONNECTION-OPTION-ERROR the \c "ssl_verify_cert" constructor option is a string that is not a boolean
        value (see @ref connectionprovider_bool_options)

        @see
        - hasDataProvider()
        - getDataProviderSubtypes()

        @since ConnectionProvider 2.0
    */
    private AbstractDataProvider getDataProviderImpl(string subtype, *hash<auto> constructor_options) {
        # the module's code creates the data provider only for code that may use the network (qore#6954)
        checkCallerClientDomains(DOM_NETWORK);
        *hash<auto> conf = DataProviderSubtypeMap{subtype};
        if (!conf) {
            throw "DATA-PROVIDER-ERROR", sprintf("ftp connections do not support data provider subtype %y; supported "
                "subtypes: %y", subtype, keys getDataProviderSubtypes());
        }
        checkSubtypeInfo();
        # the connection's server, directory and login are the subtype's: a caller cannot point it at another target,
        # and is told so rather than having its option replaced, as the poller deletes or moves the files that it
        # finds (qore#7874)
        checkSubtypeTarget(subtype, constructor_options);
        # the subtype takes the connection's TLS verification and CA certificates (qore#8744, qore#10227), and its
        # limit of the data received (qore#10296), which the options of the caller can only repeat; the
        # connection reads the certificates itself, as for its clients, so that code that may not read files can use
        # the subtype of a connection that it was lent
        hash<auto> opts = getSubtypeOptions(subtype_info{subtype},
            constructor_options - SubtypeTargetOptions - ("ssl_verify_cert", "max_response_body_size")
                - HttpConnection::ProtocolTrustOptionNames) + {"url": url};
        # the subtype makes a client of its own: with the limit of the connection's creator, also if the connection has
        # no value (qore#10305)
        opts = limitClientOptions(opts, True);
        # only the connection gives the file, so the host's permission for a reference in its location holds here
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        if (*SSLTrustStore store
                = getCaTrustStore(bindEnvReferences(opts{HttpConnection::ProtocolTrustOptionNames}))) {
            opts.ssl_trust_store = store;
        }
        return create_object(conf."class", opts - HttpConnection::ProtocolTrustOptionNames);
    }

    #! Refuses data provider subtype options that name another server, directory or login (qore#7874)
    private:internal checkSubtypeTarget(string subtype, *hash<auto> constructor_options) {
        # the user name and password that the subtype logs in with: those in the URL, else those of the options that
        # the subtype is given
        *hash<auto> ropts = getRealOptions();
        list<auto> users = (decode_url_userinfo(urlh.username, False, "FTP-URL-ERROR") ?? ropts.username,);
        list<auto> passwords = (decode_url_userinfo(urlh.password, True, "FTP-URL-ERROR") ?? ropts.password,);
        foreach string key in (("username", "password")) {
            auto v = constructor_options{key};
            if (exists v && v !== "" && !isSubtypeTargetValue(v, key == "username" ? users : passwords)) {
                throwSubtypeTargetError(subtype, key);
            }
        }

        # the TLS verification of the poller is the connection's (qore#8744): a caller cannot set another one; a
        # string is converted as that of a bool connection option is, and one that is not a boolean value, including
        # an empty string, raises the error of a bool connection option (qore#8857); an int is converted as that of
        # a bool location option is, so that 1 is the setting True of the connection (qore#8897)
        auto sv = constructor_options.ssl_verify_cert;
        if (sv.typeCode() == NT_INT) {
            sv = boolean(sv);
        } else if (sv.typeCode() == NT_STRING) {
            *bool b = parse_boolean_strict(sv);
            if (!exists b) {
                # the value of a string that is not valid in its encoding, which cannot be written as text, is not
                # given (qore#8875)
                throw "CONNECTION-OPTION-ERROR", sprintf("Connection %y (type %y) data provider %y option "
                    "\"ssl_verify_cert\" was passed with %s, which is not a boolean value; expecting for "
                    "example \"true\", \"false\", \"yes\", \"no\", \"1\" or \"0\"", name,
                    getConnectionSchemeInfo().display_name, subtype,
                    sv.isEncodingValid() ? sprintf("string %y", sv) : "a string");
            }
            sv = b;
        }
        if (exists sv && (sv.typeCode() != NT_BOOLEAN || sv !== ropts.ssl_verify_cert)) {
            throw "DATA-PROVIDER-ERROR", sprintf("ftp connection %y: the %y data provider uses the TLS verification of "
                "the connection; the \"ssl_verify_cert\" option cannot set another one; use a connection with that "
                "setting instead", name, subtype);
        }
        # the CA certificates that the server is verified against are the connection's as well (qore#10227); the file
        # cannot be given at all, as in a conn:// location, and the value is not given in the error, as it can name a
        # file of the system
        foreach string key in (HttpConnection::ProtocolTrustOptionNames) {
            auto cv = constructor_options{key};
            if (exists cv && cv !== "" && (key == "ssl_ca_file" || cv !== ropts{key})) {
                throw "DATA-PROVIDER-ERROR", sprintf("ftp connection %y: the %y data provider uses the CA certificates "
                    "of the connection; the %y option cannot set other ones; use a connection with that setting instead",
                    name, subtype, key);
            }
        }

        # the limit of the data received is the connection's (qore#10296): a caller can repeat it, but not set another
        # one; no limit is the same as 0; the value of the caller was lowered to the limit of the connection's creator,
        # if any, and so it is compared with the connection's lowered value (qore#10305)
        auto mv = constructor_options.max_response_body_size;
        if (exists mv && (mv.typeCode() != NT_INT || mv != limitClientOptions({
            "max_response_body_size": ropts.max_response_body_size ?? 0,
        }).max_response_body_size)) {
            throw "DATA-PROVIDER-ERROR", sprintf("ftp connection %y: the %y data provider uses the "
                "\"max_response_body_size\" option of the connection; an option of the data provider cannot set another "
                "limit; use a connection with that setting instead", name, subtype);
        }

        auto v = constructor_options.url;
        if (!exists v || v === "") {
            return;
        }
        if (v.typeCode() != NT_STRING) {
            throwSubtypeTargetError(subtype, "url");
        }
        hash<UrlInfo> u;
        try {
            u = parse_url(cast<string>(v));
            if (exists u.password) {
                u.password = decode_url_userinfo(u.password, True, "FTP-URL-ERROR");
            }
            if (exists u.username) {
                u.username = decode_url_userinfo(u.username, False, "FTP-URL-ERROR");
            }
        } catch (hash<ExceptionInfo> ex) {
            throwSubtypeTargetError(subtype, "url");
        }
        # the scheme, host and port are compared as the poller connects: scheme and host names without regard to
        # case, and with the default port of FTP
        if ((u.protocol ?? "ftp").lwr() != (urlh.protocol ?? "ftp").lwr()
            || (u.host ?? "").lwr() != (urlh.host ?? "").lwr()
            || (u.port ?? DefaultPort) != (urlh.port ?? DefaultPort)
            || normalizeSubtypePath(u.path) != normalizeSubtypePath(urlh.path)
            || (exists u.username && !isSubtypeTargetValue(u.username, users))
            || (exists u.password && !isSubtypeTargetValue(u.password, passwords))) {
            throwSubtypeTargetError(subtype, "url");
        }
    }

    #! Returns @ref True if the given option value is one of the connection's values
    private:internal static bool isSubtypeTargetValue(auto v, list<auto> values) {
        if (v.typeCode() != NT_STRING) {
            return False;
        }
        foreach auto value in (values) {
            if (exists value && value === v) {
                return True;
            }
        }
        return False;
    }

    #! Returns the given URL path as the poller uses it: without empty and \c "." segments and a trailing \c "/"
    /** No path (the login directory) differs from \c "/" (the root directory); \c ".." segments are kept, so that a
        path with them names another directory than the connection's
    */
    private:internal static string normalizeSubtypePath(*string path) {
        if (!path.val()) {
            return "";
        }
        list<string> segments = select path.split("/"), $1 != "" && $1 != ".";
        return "/" + segments.join("/");
    }

    #! Throws the exception for a data provider subtype option that names another server, directory or login
    private:internal throwSubtypeTargetError(string subtype, string option) {
        # the value of the option is not given, as it can hold a password
        throw "DATA-PROVIDER-ERROR", sprintf("ftp connection %y: the %y data provider uses the connection's server, "
            "directory and login (%s); the %y option names another target; use a connection to that target instead",
            name, subtype, safe_url, option);
    }

    #! Sets child data provider capabilities
    private setChildCapabilities() {
        children_can_support_apis = True;
    }

    #! Verifies that subtype info has been loaded from external modules
    /** @since ConnectionProvider 2.0
    */
    private checkSubtypeInfo() {
        if (!subtype_info) {
            loadSubtypeInfo();
        }
    }

    #! Returns a hash of supported data provider subtypes
    /** @return a hash of supported data provider subtypes

        @since ConnectionProvider 2.0
    */
    private *hash<string, *hash<string, hash<DataProviderOptionInfo>>> getDataProviderSubtypesImpl() {
        if (subtype_info) {
            return subtype_info;
        }
        loadSubtypeInfo();
        return subtype_info;
    }

    #! Loads subtype info from external modules
    private loadSubtypeInfo() {
        AutoLock guard(subtype_lck);
        # check again inside the lock
        if (subtype_info) {
            return;
        }
        foreach hash<auto> i in (DataProviderSubtypeMap.pairIterator()) {
            load_module(i.value."module");
            Class cls = Class::forName(i.value."option_class" ?? i.value."class");
            subtype_info{i.key} = cls.getConstant(i.value."options").getValue();
        }
    }

    #! Returns an @ref Qore::FtpClient "FtpClient" object
    /** @param connect if @ref True "True" then a connection is made any if there is any path in the URL a \c CWD
        operation is performed to change to the target directory
        @param rtopts this connection type does not accept any runtime option, so this parameter is ignored
    */
    private FtpClient getImpl(bool connect = True, *hash<auto> rtopts) {
        # set runtime path
        *string rtpath = rtopts.path ?* urlh.path;
        if (rtopts.path_add.val()) {
            if (rtpath !~ /\/$/ && rtopts.path_add !~ /^\//) {
                rtpath += "/";
            }
            rtpath += rtopts.path_add;
        }

        string url = self.url;
        if (opts.username.val() && opts.password.val() && (!urlh.username.val() || !urlh.password.val())) {
            # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
            url = sprintf("%s://%s:%s@%s", urlh.protocol, encode_url(opts.username, True), encode_url(opts.password, True),
                format_url_host(urlh.host));
            if (urlh.port) {
                url += sprintf(":%d", urlh.port);
            }
        }

        # create the object and perform post processing if necessary
        FtpClient fc(url);
        # only when set: without it, the process-wide TLS verification mode applies (qore#8744)
        # the CA certificates turn the verification on unless ssl_verify_cert is False (qore#10227)
        *SSLTrustStore store = AbstractConnection::getCaTrustStore(bindEnvReferences(opts));
        if (store) {
            fc.setSslTrustStore(store);
        }
        if (exists opts.ssl_verify_cert || store) {
            fc.setSslVerifyCert(opts.ssl_verify_cert ?? True);
        }
        if (exists opts.timeout) {
            fc.setTimeout(opts.timeout);
        }
        if (exists opts.max_response_body_size) {
            fc.setMaxResponseBodySize(opts.max_response_body_size);
        }
        if (connect) {
            fc.connect();
            if (rtpath.val()) {
                fc.cwd(rtpath);
                fc.path = rtpath;
            }
        }
        return fc;
    }

    #! Returns an async FTP client operation
    /** The returned object performs no blocking I/O. Its current poll operation can be submitted to an async I/O
        controller or driven directly; after each phase completes, call
        @ref FtpClientIo::FtpClientPollOperation::advancePhase() "advancePhase()" as documented by
        @ref FtpClientIo::FtpClientPollOperation "FtpClientPollOperation".

        FTP login and any runtime initial directory are performed lazily when the poll operation is driven, so
        \a connect is accepted for API compatibility but has no effect.

        @param connect ignored; the connection is established when the operation is driven
        @param rtopts supports the same \c path and \c path_add runtime options as @ref get()

        @return a @ref FtpClientIo::FtpClientPollOperation "FtpClientPollOperation"

        @since ConnectionProvider 3.1
    */
    private FtpClientIo::FtpClientPollOperation getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        *string rtpath = rtopts.path ?* urlh.path;
        if (rtopts.path_add.val()) {
            if (rtpath !~ /\/$/ && rtopts.path_add !~ /^\//) {
                rtpath += "/";
            }
            rtpath += rtopts.path_add;
        }

        *string username = decode_url_userinfo(urlh.username, False, "FTP-URL-ERROR");
        *string password = decode_url_userinfo(urlh.password, True, "FTP-URL-ERROR");
        if (opts.username.val() && opts.password.val() && (!username.val() || !password.val())) {
            username = opts.username;
            password = opts.password;
        }

        bool secure = urlh.protocol == "ftps";
        # without ssl_verify_cert, the process-wide TLS verification mode applies (qore#8744)
        # the CA certificates turn the verification on unless ssl_verify_cert is False (qore#10227)
        *SSLTrustStore store = AbstractConnection::getCaTrustStore(bindEnvReferences(opts));
        return new FtpClientIo::FtpClientPollOperation(urlh.host, urlh.port ?? 21, secure, secure,
            username, password, rtpath, opts.ssl_verify_cert ?? (store ? True : NOTHING), store,
            opts.max_response_body_size);
    }

    #! Returns an \c "ftp" or \c "ftps" scheme redirect for the given path
    /** @param path the path relative to any path in the connection URL
        @param write @ref True if the location will be written to

        @return a @ref FileLocationRedirect hash for the connection's FTP scheme; its \c fixed_opts names
        \c max_response_body_size, \c ssl_verify_cert, \c ssl_ca_file and \c ssl_ca_cert_data, so that the options of a
        \c conn:// location cannot set another limit, another TLS verification or other CA certificates than the
        connection's, and its \c secret_opts names \c ssl_ca_file, which a location cannot give at all

        @throw LOCATION-ERROR empty path; path resolves outside the connection's base path; the path contains a
        \c "\@", which could be taken for the end of user information and change the target of the location (an FTP
        location has no percent-encoding to escape it); the user name or the password has a character that the user
        information of a location cannot carry (see @ref AbstractConnection::checkFileLocationUserInfo())

        @note The returned location carries credentials; it must never appear in error messages or log output

        @since ConnectionProvider 3.1
    */
    private *hash<FileLocationRedirect> getFileLocationRedirectImpl(string path, bool write) {
        string file_path = AbstractConnection::getConfinedFileLocationPath(name, urlh.path ?? "/", path);
        # the FTP location handler does not decode percent-encoding, so a "@" cannot be escaped in the path; one
        # could be taken for the end of user information and change the target of the location (qore#8931)
        if (file_path =~ /@/) {
            throw "LOCATION-ERROR", sprintf("the path of a file location of FTP connection %y cannot contain a "
                "\"@\" character", name);
        }

        # build the authority, merging in credentials from options when the URL does not carry them; this mirrors
        # the URL handling in getImpl()
        # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
        string host = format_url_host(urlh.host);
        string authority;
        if (opts.username.val() && opts.password.val() && (!urlh.username.val() || !urlh.password.val())) {
            AbstractConnection::checkFileLocationUserInfo(name, opts.username, opts.password);
            authority = sprintf("%s:%s@%s", encode_url(opts.username, True), encode_url(opts.password, True), host);
        } else if (urlh.username.val() && urlh.password.val()) {
            AbstractConnection::checkFileLocationUserInfo(name, urlh.username, urlh.password);
            authority = sprintf("%s:%s@%s", urlh.username, urlh.password, host);
        } else {
            authority = host;
        }
        if (urlh.port) {
            authority += sprintf(":%d", urlh.port);
        }

        # the connection's TLS verification setting, CA certificates and limit of the data received, only when set:
        # without them, the process-wide TLS verification mode and CA certificates apply (qore#8744, qore#10227), and
        # there is no limit; a location option cannot set other ones, as for the ftppoller data provider; only a read
        # has the limit (qore#10295)
        *hash<auto> given = bindEnvReferences(opts);
        return <FileLocationRedirect>{
            "scheme": urlh.protocol.val() ? urlh.protocol : "ftp",
            "location": authority + file_path,
            "opts": (map {$1: given{$1}}, FileLocationOptions,
                exists given{$1} && !(write && $1 == "max_response_body_size")) ?* NOTHING,
            "fixed_opts": FileLocationOptions,
            "secret_opts": FileLocationSecretOptions,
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
