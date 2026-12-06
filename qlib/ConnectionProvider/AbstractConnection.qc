# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore AbstractConnection class definition

/*  AbstractConnection.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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
/** @defgroup PingFlags Ping Flags
*/
#/@{
#! Ping flag: throw exception on error
public const int PF_THROW_EXCEPTION = (1 << 0);

#! Ping flag: automatic / scheduled ping
/** This should be set internally when calling ping() and can be used by connection classes to selectively disable
    automatic pings, for example, for metered or rate-limited connections
*/
public const int PF_AUTOMATIC_PING =  (1 << 1);
#/@}

/** @defgroup ConnectionCustomizationStatuses Connection Customization Statuses
*/
#/@{
#! Customization status: unsupported
public const string CCS_UNSUPPORTED = "unsupported";

#! Customization status: uncustomized
/** The connection supports customization, but customization has not yet been started
*/
public const string CCS_UNCUSTOMIZED = "uncustomized";

#! Customization status: in-progress
/** The connection supports customization, and customization is currently in progress
*/
public const string CCS_IN_PROGRESS = "in-progress";

#! Customization status: customized
/** The connection supports customization, and customization has been completed
*/
public const string CCS_CUSTOMIZED = "customized";
#/@}

#! Abstract base class for connections
/** this class can be specialized to provide for user-defined connection types

    @par Lending a Connection
    A connection object that trusted code lends to restricted or sandboxed code (see @ref sandbox_lent_connections)
    lends its configuration with it: the code that holds the object can read its URL, options and credentials, as it can
    use its clients (see @ref sandbox_lent_ownership).  Code that may not receive the host's secrets (sandboxed code,
    and code restricted from external information) gets connection objects from lookup functions such as
    @ref ConnectionProvider::get_connection() "get_connection()" only from modules that resolve names for it (see
    @ref connectionprovider_caller_scoped), and other connection objects only when trusted code lends or grants them or
    when it creates them itself.  A host that wants restricted code to use a connection without its credentials lends it
    a data provider or a client created from the connection instead: a data provider does not give restricted code that
    it is lent the connection object that it was created from, nor credentials that it keeps itself, while restricted
    code that created the data provider itself gets them (see checkCallerMayReceiveConnection()), and a client, also
    the client that a data provider uses and returns, keeps its credentials from restricted code only where its class
    documents it.

    @deprecated use AbstractConnectionWithInfo instead
*/
public class AbstractConnection inherits Qore::Serializable, Logger::LoggerWrapper, OptionHelper {
    public {
        #! Connection name
        string name;

        #! Display name
        string display_name;

        #! Connection short description in plain text
        *string short_desc;

        #! Connection description with markdown formatting
        string desc;

        #! Connection URL (potentially with password info)
        string url;

        #! "safe" URL (password information removed)
        string safe_url;

        #! A string containing the real URL using a non-abstract / technical scheme
        string real_url;

        #! original connection options
        *hash<auto> orig_opts;

        #! connection options
        *hash<auto> opts;

        #! broken down URL hash (as returned by @ref Qore::parse_url())
        hash<auto> urlh;

        #! date/time of last check/ping
        *date last_check;

        #! status string; in case of a connection error this string will be the error string
        /** \c "not checked" until the connection is checked by a ping or a connection is made with it; then \c "OK"
            or the error string of the last failed check
        */
        string status = "not checked";

        #! connection status flag: @ref True "True" only when the connection has been proven to be up
        /** A connection is not up until it is proven to be up: this flag is @ref False "False" for a connection that
            has never been checked (then @ref status is \c "not checked" and @ref last_check is @ref nothing, so a
            reader can tell a connection that was never checked from one that is down).

            It is set to @ref True "True" by a successful ping (@ref handlePingSuccess(), called by @ref ping() and by
            connection monitoring), by a successful connection made with @ref get() with \a connect
            @ref True "True", and by the first connection that an async HTTP or REST client acquired with
            @ref getAsync() makes (when its first request is submitted on a connection made successfully; see
            \c watchFirstConnection(); <a href="https://github.com/qoretechnologies/qore/issues/7274">issue 7274</a>),
            unless the last ping failed, and to @ref False "False" by a failed ping (@ref handlePingFailed()), also one
            that throws its error.  It is not changed by:
            - an object acquired with \a connect @ref False "False" with @ref get(), or an object acquired with
              @ref getAsync() before it has connected, which do not prove that the connection can be made (async
              objects connect on demand); a connection used only through the data providers that use async clients
              (the REST connections' data providers, for example) comes up with their first connection
            - a connection that cannot be made with @ref get() or @ref getAsync(), which sets @ref status to its error
              only (issue #4852)
            - an automatic ping (@ref PF_AUTOMATIC_PING) skipped because the connection disables automatic pings
            - a successful connection made with @ref get() after a failed ping: a connection that a ping found down
              comes up with a successful ping, whose transition a monitor handles

            What a ping checks depends on the connection class (its \c pingImpl() method): by default it makes a connection
            with @ref get(), and connection classes check more, such as a request to the server.  A REST connection
            without the \c ping_method option, for example, checks its configuration (a connection that is not yet
            authorized fails) and that the server can be reached (TCP and TLS), but not its credentials or its
            authorization against the server, which only a ping with \c ping_method or a request checks; up then
            means reachable and configured, not authenticated.

            A connection object restored by deserialization or copied keeps the state of the object it was made from,
            except that a connection serialized with the status \c "not checked" is restored as not up (one
            serialized before %ConnectionProvider 3.1 has \c up @ref True "True" with that status).  A connection
            serialized before %ConnectionProvider 3.1 that was never pinged but whose connection failed with
            @ref get() has \c up @ref True "True" with the error as its status, which cannot be told apart from a
            connection that was up, and it is restored as up.  The state is
            changed and read under a lock, so @ref up and @ref status are consistent in @ref getInfo().

            @since %ConnectionProvider 3.1 a connection that was never checked is not up (it was up before)
        */
        bool up = False;

        #! monitoring flag
        bool monitor;

        #! date/time of last update
        date updated;

        #! set to @ref True "True" for loopback connections
        bool loopback = False;

        #! Customization support?
        bool supports_customization = False;

        #! Customization status
        string customization_status = CCS_UNSUPPORTED;

        #! Customization timestamp
        *date customization_timestamp;

        #! optional code for default post-processing of objects created by getImpl()
        /** must take the connection object and the object created as arguments

            @deprecated use setPostProcessing(), whose code sandboxed code cannot read: any code can read this public
            member, also the code of sandboxed tenants, which would get the host's code (qore#6749); code set with
            setPostProcessing() is used instead of the code set here
        */
        static *code post_processing;

        #! enabled/disabled indicator flag
        bool enabled = True;

        #! locked/unlocked flag
        bool locked = False;

        #! debug data flag; to be used an an indication for a higher-level implementation
        bool debug_data = False;

        #! connection tags; user-defined key-value pairs
        hash<auto> tags = {};

        #! if the data provider or any of its children support requests (APIs)
        bool children_can_support_apis = False;

        #! if the data provider or any of its children support records
        bool children_can_support_records = False;

        #! if the data provider or any of its children support events
        bool children_can_support_observers = False;

        #! if the data provider or any of its children support messages
        bool children_can_support_messages = False;

        #! if the data provider or any of its children support transaction management
        bool children_can_support_transactions = False;

        #! internal tags (serializable)
        hash<auto> internal_info;

        #! If automatic pings are disabled
        bool disable_automatic_pings;

        #! internal transient tags (non-serializable)
        transient hash<auto> transient_info;

        #! Connection feature: Logger support
        /** Indicates that connection objects support setting / updating a logger interface object in the connection
        */
        const string CF_LOGGER = "logger";

        #! Connection feature: Update Options support
        /** Returned as a connection feature indicating that the connection object inherits
            @ref UpdateOptionsInterface and therefore supports setting a closure to update connection options in
            external systems (in blocking I/O calls)

            @see @ref UpdateOptionsInterface
        */
        const string CF_UPDATE_OPTIONS = "update-options";

        #! Connection feature: file location support
        /** Indicates that the connection can be used in \c "conn://" file locations with the
            \c FileLocationHandler module

            @see
            - @ref supportsFileLocations()
            - @ref getFileLocationRedirect()
            - @ref getFileLocationHandler()

            @since ConnectionProvider 3.1
        */
        const string CF_FILE_LOCATIONS = "file-locations";

        #! Default option description
        const string DefaultDescription = "n/a; update connection to use the `AbstractConnectionWithInfo` class instead";

        #! Connection info keys mapped 1:1 to DataProviderOptionInfo keys
        const list<string> CommonConnectionKeys = (
            "allowed_values",
            "allowed_values_creatable",
            "default_value",
            "desc",
            "display_name",
            "example_value",
            "short_desc",
            "sensitive",
        );

        #! Header names that always carry credentials and are redacted in connection information, in lower case
        /** @since ConnectionProvider 3.1
        */
        const hash<string, bool> SensitiveHeaders = {
            "authorization": True,
            "proxy-authorization": True,
            "cookie": True,
            "set-cookie": True,
            "x-api-key": True,
            "api-key": True,
            "apikey": True,
            "x-auth-token": True,
            "x-amz-security-token": True,
            "unstructured-api-key": True,
            "ocp-apim-subscription-key": True,
            "x-key": True,
        };

        #! Text of the case-insensitive regex literal used by @ref isSensitiveHeader()
        /** @since ConnectionProvider 3.1
        */
        const string SensitiveHeaderPattern = "token|secret|api-?key|password|auth";
    }

    private:internal {
        #! Shortest sensitive value (in bytes) matched as a substring inside a header value
        const int MinimumRedactedSecretLength = 4;

        #! The most bytes and rewrites that the normalization of one header value handles one at a time
        /** A value that needs more is redacted without being compared (see normalizeBytes()); runs of bytes that
            take part in no rewrite, and a \c '%' followed by repeated \c "25", do not count
        */
        const int MaximumHeaderDecodeSteps = 16384;

        #! Connection option names that carry outgoing HTTP headers
        const list<string> HeaderOptionNames = ("headers", "ping_headers");
    }

    #! creates the AbstractConnection object
    /** @param name the name of the connection
        @param desc connection description
        @param url connection URL (potentially with password info)
        @param monitor monitoring flag
        @param opts connection options
        @param urlh broken down URL hash (as returned by @ref Qore::parse_url())
        @param safe_url "safe" URL (password information removed); if not set this will be set automatically by
        calling @ref getSafeUrl()
        @param enabled enabled/disabled flag

        @note use constructor(\c hash&lt;auto&gt; config, \c *hash&lt;auto&gt; attr) instead

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
        @throw CONNECTION-URL-ERROR URL is invalid, because it contains control characters

        @throw PERMISSION-DENIED the calling code is restricted from the functional domain of the connection's
        clients (see getConnectionDomainsImpl()); a connection is a capability of the code that creates it, also
        when it is deserialized (qore#7052)
    */
    deprecated
    constructor(string name,
            string desc,
            string url,
            bool monitor,
            *hash opts,
            hash urlh,
            *string safe_url,
            *bool enabled) {
        # remove "enabled" option from option hash, if any
        *bool opt_enabled = remove opts.enabled;
        hash<auto> attributes = {
            "monitor": monitor,
            "enabled": enabled ?? opt_enabled ?? True,
        };
        constructorInit({
            "name": name,
            "desc": desc,
            "url": url,
            "opts": opts,
        }, attributes);
    }

    #! creates the AbstractConnection object
    /** @param name the name of the connection
        @param description connection description
        @param url connection URL (potentially with password info)
        @param attributes various attributes; see below
        @param options connection options
        @param logger any logger interface to use for the connection

        @par Attributes
        Attributes are special flags for given connection - stored as public
        attributes of the object instance.
        For now there are:
        - \c enabled (bool), default \c True
        - \c monitor (bool), default \c True
        - \c locked (bool), default \c False
        - \c tags (hash), no default value

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
        @throw CONNECTION-URL-ERROR URL is invalid, because it contains control characters

        @note use constructor(\c hash&lt;auto&gt; config, \c *hash&lt;auto&gt; attr) instead

        @throw PERMISSION-DENIED the calling code is restricted from the functional domain of the connection's
        clients (see getConnectionDomainsImpl()); a connection is a capability of the code that creates it, also
        when it is deserialized (qore#7052)
    */
    deprecated constructor(string name, string description, string url, hash<auto> attributes = {},
            hash<auto> options = {}, *LoggerInterface logger) : LoggerWrapper(logger) {
        constructorInit({
            "name": name,
            "desc": description,
            "url": url,
            "opts": options,
        }, attributes);
    }

    private:internal {
        #! Refuses sandboxed callers a connection of a module with uncontrolled external I/O
        /** Created with the connection, also when it is deserialized, so that it runs with the connection's
            provenance; created while serving a sandboxed caller, it would run under that caller's sandbox for every
            caller
        */
        transient DataProvider::DataProviderSandboxCheck sandbox_check();

        #! Serializes the changes of the connection's state (@ref up and @ref status) and their reads (issue #7236)
        transient Mutex state_lock();

        #! @ref True "True" while the last ping failed: then only a successful ping marks the connection up again
        /** A connection made with get() marks only a connection that no failed ping marked down up, so that a
            connection that a monitor saw go down comes up through a ping and its transition handling (issue #7236)
        */
        bool down_by_ping;

        #! The functional domains that the code that created the connection is restricted from (qore#6981)
        /** Set when the connection is created, also when it is deserialized: code restricted from the domains that
            the connection's clients use cannot create the connection (qore#7052; see checkCreation() and
            getConnectionDomainsImpl())
        */
        transient int creator_restrictions = AbstractConnection::getCreatorRestrictions();

        #! The functional domains of a connection that the code that created it is restricted from, as \c isLentToRestricted() answers (qore#5742)
        /** As @ref creator_restrictions, but inside a method of a lent object the code that the object was lent to
            counts; set when the connection is created, also when it is deserialized; see takeLentTargetSnapshot()
        */
        transient int creator_lent_restrictions = AbstractConnection::getCreatorLentRestrictions();

        #! The proof that the code that created the connection may create an HTTP client connection manager (qore#7262)
        /** Taken when the connection is created, also when it is deserialized, and bound to the connection's URL then;
            get() and getAsync() grant it to the next HTTP client created in their thread (see
            HttpClientIo::HttpClientCreatorProofGrant), so a connection that trusted code created and lent creates
            clients for the code that uses it that are the trusted code's, which reach only the connection's target.
            It is never handed to the connection's class
        */
        transient *HttpClientIo::HttpClientCreatorProof creator_proof;

        #! The members that the connection's clients are created from, as the code that created it set them (qore#7327)
        /** Taken when the connection is created, also when it is deserialized; see checkLentTarget()
        */
        transient *hash<auto> creator_target;

        #! Whether the code that created the connection may load Java and Python classes and native code (qore#5742)
        /** Taken when the connection is created, also when it is deserialized: @ref False "False" if the creating code
            is restricted from the \c UNCONTROLLED_API functional domain (with
            @ref Qore::PO_NO_UNCONTROLLED_APIS "PO_NO_UNCONTROLLED_APIS" or @ref Qore::PO_LOCKDOWN "PO_LOCKDOWN"), or if
            a sandbox that does not trust it with uncontrolled APIs governs it; see isCreatorClassOption()
        */
        transient bool creator_may_load_classes = AbstractConnection::getCreatorMayLoadClasses();

        #! The test hook called after a lent connection was checked (see dbgSetLentTargetHook(); qore#7327)
        static *code<nothing(AbstractConnection)> dbg_lent_target_hook;

        #! The one-character byte strings of the byte values 0 - 255 (see byteString())
        static list<string> byte_chars = AbstractConnection::makeByteChars();

        #! The hexadecimal digit values of the byte values 0 - 255 (-1 for a byte that is not a digit)
        static list<int> hex_val = AbstractConnection::makeHexValues();

        #! The kinds of the byte values 0 - 255 for normalizeBytes(): 1: a hexadecimal digit, 2: a UTF-8 continuation byte, 3: a byte that starts a rewrite (\c '%', \c 0xc0, \c 0xc1, \c 0xe0, \c 0xf0), 0: another byte
        static list<int> byte_kind = AbstractConnection::makeByteKinds();

%ifdef QoreDebug
        #! The steps of the normalization of header values for redaction (see dbgTakeHeaderRedactionOps())
        static int dbg_redaction_ops;

        #! Serializes the changes of dbg_redaction_ops
        static Mutex dbg_redaction_ops_lock();
%endif
    }

    #! creates the AbstractConnection object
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
        @throw CONNECTION-URL-ERROR URL is invalid, because it contains control characters
        @throw PERMISSION-DENIED the calling code is restricted from the functional domain of the connection's
        clients (see getConnectionDomainsImpl()); a connection is a capability of the code that creates it, also
        when it is deserialized (qore#7052)
    */
    constructor(hash<auto> config, *hash<auto> attr) {
        constructorInit(config, attr);
    }

    #! Returns the connection name
    /** @return the connection name

        @since %ConnectionProvider 1.7
    */
    string getName() {
        return name;
    }

    #! Returns the connection display name
    /** @return the connection display name

        @since %ConnectionProvider 2.0
    */
    string getDisplayName() {
        return display_name;
    }

    #! Returns the connection short description
    /** @return the connection short description

        @since %ConnectionProvider 2.0
    */
    string getShortDescription() {
        return short_desc;
    }

    #! Returns the connection description
    /** @return the connection description

        @since %ConnectionProvider 1.7
    */
    string getDescription() {
        return desc;
    }

    #! Returns the connection URL
    /** @return the connection URL

        @since %ConnectionProvider 1.7
    */
    string getUrl() {
        return url;
    }

    #! Returns the connection safe URL (without password info)
    /** @return the connection safe URL (without password info); the URL that the connection shows when this method
        is called (see getShownUrl())

        @since %ConnectionProvider 1.7
    */
    string getSafeUrl() {
        return getShownUrl();
    }

    #! Returns True if the connection requires OAuth2 authorization before it can be used
    /** @return @ref True if the connection requires OAuth2 authorization, @ref False if already authorized, or the
        connection does not support authorization

        This base class method returns @ref False by default

        @since %ConnectionProvider 2.0
    */
    bool needsAuth() {
        return False;
    }

    #! Returns the data provider application name this connection serves, if any
    /** @return the data provider application name this connection serves, if any

        @since %ConnectionProvider 2.0
    */
    *string getAppName() {
        # intentionally empty
    }

    #! Refuses a sandboxed caller a connection of a module that registers an app with uncontrolled external I/O
    /** A connection of a module that registers an app with
        @ref DataProvider::DataProviderAppInfo::external_io "external_io" and without
        @ref DataProvider::DataProviderAppInfo::sandbox_aware "sandbox_aware" (see the DataProvider module's
        documentation of apps with external I/O) does that I/O for its callers, so a sandboxed caller
        is refused it, also when trusted code created the connection: get(), getAsync(), ping(),
        getFileLocationHandler() and getFileLocationRedirect() call this method first.  The connection's class
        hierarchy decides, as DataProvider::DataProviderSandboxCheck describes, so a subclass defined elsewhere is
        refused like the class that it inherits.

        A connection subclass calls this method in any other public method that does I/O.  Code that serves a
        sandboxed caller on a thread that no sandbox governs (ex: a request of a sandboxed user handled by a server
        thread) calls it with @p sandboxed set to @ref True.

        @param sandboxed whether the caller is sandboxed; if not given, Qore::SandboxManager::isRestricted() decides

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        network or filesystem I/O that the sandbox does not control and that is not declared sandbox-aware

        @par Example:
        @code{.py}
# a sandboxed user's request, served on a server thread
conn.checkSandboxAccess(True);
        @endcode

        @since %ConnectionProvider 3.1
    */
    checkSandboxAccess(*bool sandboxed) {
        if (!(sandboxed ?? SandboxManager::isRestricted())) {
            return;
        }
        if (sandbox_check.needsCheck(True)) {
            sandbox_check.check("connection", name, (Class::getClass(self),), True);
        }
    }

    #! Returns a redirect to an existing file location scheme for the given path, if supported
    /** @param path the path relative to the connection's own base location
        @param write @ref True if the location will be written to, @ref False if it will be read

        @return a @ref FileLocationRedirect hash, or @ref nothing if this connection does not support file locations
        by redirect

        Connections that map cleanly onto a scheme already supported by the \c FileLocationHandler module (the local
        filesystem, FTP, SFTP, plain HTTP) implement this method rather than implementing file I/O themselves; the
        \c "conn://" location handler re-enters normal dispatch for the returned scheme, so that handler's blocking,
        streaming, and polling implementations are all reused unchanged.

        Connections carrying state that cannot be expressed in a URL (OAuth2 tokens with automatic refresh,
        SPNEGO configuration, certificate data supplied inline, per-connection headers) implement
        @ref getFileLocationHandler() instead.

        @note The returned location may contain password information; implementations must never place it in an
        exception message or log entry

        @since ConnectionProvider 3.1

        @see
        - @ref supportsFileLocations()
        - @ref getFileLocationHandler()
    */
    *hash<FileLocationRedirect> getFileLocationRedirect(string path, bool write) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the redirect's location is derived from the connection's members (qore#7327)
        return getLentTargetSource().getFileLocationRedirectImpl(path, write);
    }

    #! Returns @ref True if this connection provides a native file location handler
    /** @return @ref True if this connection provides a native file location handler

        @since ConnectionProvider 3.1

        @see getFileLocationHandler()
    */
    bool supportsFileLocations() {
        return supportsFileLocationsImpl();
    }

    #! Returns a native file location handler object for this connection
    /** @return an object inheriting \c FileLocationHandler::AbstractFileLocationHandler

        A connection that reads its configured TLS files remains subject to the active sandbox's filesystem policy.

        @throw FILE-LOCATION-UNSUPPORTED this connection does not provide a native file location handler

        @note The return type is declared as @ref object_type "object" rather than as the concrete handler class
        deliberately.  Declaring the real type would introduce a hard dependency from this module on the
        \c FileLocationHandler module; \c FileLocationHandler is a leaf utility whose only dependency is \c Util and
        which sits below this module in the dependency graph (\c RestClient requires both, and
        @ref ConnectionProvider::HttpConnection "HttpConnection" documents its \c ssl_cert_path and \c ssl_key_path
        options as being resolved through it).  Adding the edge would pull \c DataProvider, \c AsyncSocketIo,
        \c reflection, \c ProviderIndexUtil, and \c Logger into every consumer of a file location, and would turn any
        future reverse dependency into a load cycle.  Do not "correct" this to a concrete type.

        @since ConnectionProvider 3.1

        @see
        - @ref supportsFileLocations()
        - @ref getFileLocationRedirect()
    */
    object getFileLocationHandler() {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the handler's client is created from the connection's members (qore#7327)
        return getLentTargetSource().getFileLocationHandlerImpl();
    }

    #! Sets or clears the default post-processing code of the objects that every connection creates
    /** The code is called with the connection object and the object created by getImpl() or getAsyncImpl() each time
        get() or getAsync() of any connection returns an object, for every caller.

        @param callback the code to call, or @ref nothing "NOTHING" to clear it; it takes the connection object
        and the object created as arguments

        @throw SANDBOX-REGISTRATION-ERROR the calling code is sandboxed or acts for sandboxed code: the code is
        process-wide and runs for every caller

        @note code set here is used instead of the code of the deprecated @ref post_processing member, which any code
        can read

        @since ConnectionProvider 3.1
    */
    static setPostProcessing(*code callback) [dom=PROCESS_CONTROL] {
        # process-wide: it runs for every caller, of other tenants and of trusted code (qore#6749)
        SandboxManager::checkProcessWideRegistrationOf("set the default post-processing code of connections", callback);
        ConnectionPostProcessing::callback = callback;
    }

    #! Returns the default post-processing code of the objects that every connection creates
    /** @return the code set with setPostProcessing(), else the code of the deprecated @ref post_processing member, or
        @ref nothing "NOTHING" if neither is set or if the calling code is sandboxed or acts for sandboxed code, which
        does not get the host's code (see @ref sandbox_process_wide_registries)

        @since ConnectionProvider 3.1
    */
    static *code getPostProcessing() [dom=PROCESS_CONTROL] {
        # the code is process-wide and configured by the host: not handed to sandboxed code (qore#6749)
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            return;
        }
        return ConnectionPostProcessing::callback ?? post_processing;
    }

    #! Checks if the calling code may receive a connection or its credentials from an object holding it
    /** A client or data provider that holds a connection, or credentials taken from one, calls this method in each
        public method that returns them, with the program id of the code that created the object (its owner, recorded
        with @ref Qore::SandboxManager::getCallerProgramId() "SandboxManager::getCallerProgramId()" when the object is
        created), and if it returns @ref True, calls
        @ref Qore::SandboxManager::checkSecretAccess() "SandboxManager::checkSecretAccess()" with the owner too: a host
        that lends restricted code such an object grants it the use of the connection, but not the connection object
        itself, which would lend it the connection's configuration and credentials as well (see
        @ref sandbox_lent_connections), while restricted code that created the object itself, from a connection of its
        own or one that it was lent, reads what the object holds.

        The calling code is restricted here if it may not receive the host's secrets
        (@ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()":
        code that a sandbox governs, or code restricted from external information), or if it is restricted from a
        functional domain of connections (\c NETWORK, \c FILESYSTEM or \c DATABASE), as
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()" judges it: in a method
        of an object that the host lent, the code that the object was lent to counts, and the methods of an object
        that restricted code created run as that code's, so unrestricted code that did not create such an object is
        refused as well.  Code that is not restricted is not checked, and the method returns @ref False for it.  The
        host's own code that restricted code calls answers for itself: a host that hands restricted code such a
        function or method of its own grants what it returns.

        For restricted code, the method returns @ref True after refusing the code that a sandbox does not restrict as
        @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()" judges it (code that parse options
        restrict, and code that a sandbox governs that trusts it with uncontrolled APIs), unless its program is the
        owner, as @ref Qore::SandboxManager::checkSecretAccess() "checkSecretAccess()" lets such code through; it
        fails closed: an object whose owner is unknown refuses such code.  The
        @ref Qore::SandboxManager::checkSecretAccess() "checkSecretAccess()" call that follows decides for the code
        that a sandbox restricts and for tenants (also for the library code that acts for them, and for a class that
        they declared, which it refuses): it must be made by the method that returns the secret itself, as its
        decision reads the frame of the method that calls it, so this method cannot make it.

        A copy of the object keeps the owner of the object that it copies, a deserialized object is owned by the code
        that deserializes it (which holds what was serialized), and an object that the object creates to share what it
        holds (a child data provider) is given its owner where the class says so; a class whose child takes a secret
        from a client, which can be lent, gives the child no owner, so that it refuses all restricted code.

        @param owner the program id of the code that created the object, or @ref nothing if it is unknown
        @param what what the method returns, for the exception's message (ex: \c "connection")

        @return @ref True if the calling code is restricted, and the method that returns the secret must call
        @ref Qore::SandboxManager::checkSecretAccess() "SandboxManager::checkSecretAccess()" itself; @ref False if
        the calling code is not restricted

        @throw PERMISSION-DENIED the calling code is restricted, a sandbox does not restrict it, and its program is not
        \a owner

        @par Example:
        @code{.py}
class MyDataProvider inherits AbstractDataProvider {
    private:internal {
        transient *int owner = SandboxManager::getCallerProgramId();
    }

    ...

    *MyRestConnection getConnection() {
        if (AbstractConnection::checkCallerMayReceiveConnection(owner, "connection")) {
            SandboxManager::checkSecretAccess(owner, "connection");
        }
        return conn;
    }
}
        @endcode

        @since ConnectionProvider 3.1
    */
    static bool checkCallerMayReceiveConnection(*int owner, string what) {
        if (SandboxManager::callerMayReceiveHostSecrets()
            && !SandboxManager::isLentToRestricted(DOM_NETWORK | DOM_FILESYSTEM | DOM_DATABASE)) {
            return False;
        }
        # code that a sandbox restricts is checked by SandboxManager::checkSecretAccess() in the method that returns
        # the secret, which lets other code through; such code gets the secret only from an object that it created
        if (!SandboxManager::isRestricted()) {
            *int caller = SandboxManager::getCallerProgramId();
            if (!exists owner || !exists caller || caller != owner) {
                throw "PERMISSION-DENIED", sprintf("restricted code cannot take the %s of an object that it does not "
                    "own: a client or data provider that is lent grants the use of its connection, but not the "
                    "connection object or its credentials", what);
            }
        }
        return True;
    }

    #! Resolves a file location path against a connection base path, rejecting any result outside the base
    /** @param conn_name the connection name; used in error messages
        @param base the connection's base path; use \c "/" for no confinement
        @param path the path from the location string, relative to \a base

        @return the resolved absolute path, always strictly below \a base

        A leading slash in \a path does not make it absolute; file location paths are always relative to the
        connection's own base location.  \c ".." segments are resolved before the containment check, so a path that
        would escape the base is rejected rather than followed.

        @throw LOCATION-ERROR empty path; path resolves outside the connection base

        @note The exception message names the offending relative path only, never the resolved absolute path, so
        that error output cannot be used to probe the layout outside the base

        @since ConnectionProvider 3.1
    */
    static string getConfinedFileLocationPath(string conn_name, string base, string path) {
        # a leading slash does not make the path absolute here; it is always relative to the connection base
        path =~ s/^\/+//;
        if (!path.val()) {
            throw "LOCATION-ERROR", sprintf("connection %y: file location is missing a file path", conn_name);
        }

        string base_norm = normalize_dir_unix(base.val() ? base : "/", "/");
        string rv = normalize_dir_unix(base_norm + "/" + path, "/");

        # the result must be strictly below the base; naming the base directory itself is not a file location
        string prefix = base_norm == "/" ? "/" : base_norm + "/";
        if (rv.substr(0, prefix.length()) != prefix) {
            throw "LOCATION-ERROR", sprintf("connection %y: file location path %y resolves outside the "
                "connection's base directory", conn_name, path);
        }
        return rv;
    }

    #! returns a hash with the results of the ping operation
    /** @param throw_exception throw an exception if a connection error occurs

        @return a @ref PingInfo hash
    */
    hash<PingInfo> ping(bool throw_exception) {
        return ping(throw_exception ? PF_THROW_EXCEPTION : 0);
    }

    #! returns a hash with the results of the ping operation
    /** @param ping_flags see @ref PingFlags for more information

        @return a @ref PingInfo hash

        A successful ping marks the connection up (@ref handlePingSuccess()), and a failed ping marks it down
        (@ref handlePingFailed()), also when @ref PF_THROW_EXCEPTION is set and the error is thrown; see @ref up.

        An automatic ping (@ref PF_AUTOMATIC_PING) of a connection whose automatic pings are disabled (the
        \c disable_automatic_pings option) checks nothing: it leaves @ref up, @ref status and @ref last_check as they
        are and returns \c ok @ref True "True" with \c ping_info <tt>{"skipped": True}</tt>

        @since
        - %ConnectionProvider 2.0
        - %ConnectionProvider 3.1 a failed ping marks the connection down also when its error is thrown, and a
          skipped automatic ping does not mark it up
    */
    hash<PingInfo> ping(int ping_flags = 0) {
        # before the ping: a refused caller does not change the status of the connection for its other users
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # a ping creates a client from the connection's members, which restricted code that was lent the connection
        # can change (qore#7327); refused before the status of the connection changes; the ping, which changes the
        # status of this object, creates its client with getLentTargetSource()
        checkLentTarget();
        hash<PingInfo> rv(self{"name", "desc", "opts"} + {
            "ping_flags": ping_flags,
        });
        # Ping results are diagnostics, including when authentication fails. Apply
        # the same sensitive-option policy as getInfo() before returning either result.
        rv.opts = getSafeOptions(rv.opts);
        rv.url = getShownUrl();

        # issue #7236: an automatic ping of a connection whose automatic pings are disabled checks nothing, so it
        # leaves the state of the connection (up, status and last_check) as it is
        if ((ping_flags & PF_AUTOMATIC_PING) && disable_automatic_pings) {
            return rv += {
                "ok": True,
                "time": 0s,
                "info": "automatic pings are disabled; the connection was not checked",
                "ping_info": {"skipped": True},
            };
        }

        date start = now_us();
        last_check = start;

        try {
            return pingIntern(rv);
        } catch (hash<ExceptionInfo> ex) {
            # the start of the ping, not last_check, which a connection made by the ping sets as well
            date delta = now_us() - start;
            # issue #7236: a failed ping marks the connection down, also when the error is thrown; a connection made
            # by the ping before it failed has marked it up
            handlePingFailed(delta, ex);
            if (ping_flags & PF_THROW_EXCEPTION) {
                rethrow;
            }
            return rv += {
                "ok": False,
                "time": delta,
                "info": sprintf("%s: %s", ex.err, ex.desc),
                "ex": check_exception_serializable(ex),
            };
        }
    }

    #! Called after a new connection object is created from an existing connection
    /** @param old the old connection object
    */
    persistInfo(AbstractConnection old) {
        # intentionally empty
    }

    #! Starts customization for the object
    /** @param restart restart any customization in progress

        @throw CUSTOMIZATION-UNSUPPORTED this exception is thrown if the connection does not support customization
        @throw CUSTOMIZATION-IN-PROGRESS this exception is thrown if customization is already in progress and
        \a restart is not @ref True
    */
    startCustomization(*bool restart) {
        if ((customization_status == CCS_IN_PROGRESS) && !restart) {
            throw "CUSTOMIZATION-IN-PROGRESS", "Customization in progress; set the restart flag to restart "
                "connection customization";
        }
        startCustomizationImpl();
    }

    #! performs the ping by executing get(); returns a @ref PingInfo hash
    private hash<PingInfo> pingIntern(hash<PingInfo> rv) {
        date start = now_us();
        pingImpl();
        date delta = now_us() - start;
        handlePingSuccess(delta);
        return rv += {
            "ok": True,
            "time": delta,
            "info": "OK",
        };
    }

    #! returns a @ref ConnectionInfo hash of information about the connection
    /** @param with_password determines if the password is returned or not

        @return a @ref ConnectionInfo hash of information about the connection

        @deprecated use getInfo(\c *hash&lt;auto&gt; opts) instead
    */
    hash<ConnectionInfo> getInfo(bool with_password = False) {
        return getInfo({
            "with_passwords": with_password,
        });
    }

    #! returns a @ref ConnectionInfo hash of information about the connection
    /** @param opts connection information options; options are connection-specific; the only universal option is
        \c with_passwords: if @ref True, then passwords are returned in the info hash

        @return a @ref ConnectionInfo hash of information about the connection

        @note Some of the information in this hash may be non-serializable objects, for a method that returns only
        serializable information about the connection, see @ref getInfoAsData()
    */
    hash<ConnectionInfo> getInfo(*hash<auto> opts) {
        # issue #7236: up and status are read together
        hash<auto> state;
        {
            AutoLock al(state_lock);
            state = self{"status", "up"};
        }
        hash<ConnectionInfo> h = cast<hash<ConnectionInfo>>(state + self{
            "name", "display_name", "short_desc", "desc", "url", "monitor", "last_check", "updated",
            "loopback", "enabled", "locked", "supports_customization", "customization_status",
            "customization_timestamp", "debug_data", "tags", "children_can_support_apis",
            "children_can_support_records", "children_can_support_observers", "children_can_support_messages",
            "children_can_support_transactions",
        } + {
            "type": getType(),
            "url_hash": urlh,
            "has_provider": hasDataProvider(),
            "features": getFeatures(),
            "dataprovider_subtypes": getDataProviderSubtypes(),
            "needs_auth": needsAuth(),
        });
        if ((*string app = getAppName()).val()) {
            h.app = app;
        }
        h.opts = orig_opts;
        if (!opts.with_passwords) {
            h.url = getShownUrl();
            delete h.url_hash.password;
            # remove all sensitive option values as well
            h.opts = getSafeOptions(h.opts);
        }
        # sort options by key
        if (h.opts) {
            h.opts = h.opts{sort(keys h.opts)};
        }
        return h;
    }

    #! Returns the safe URL that the connection shows, made when it is shown
    /** Used for getSafeUrl(), the \c url of the information (getInfo() without the \c with_passwords option) and
        the ping results of the connection; the base implementation returns the \c safe_url member, which is made when
        the connection is created; a connection whose safe URL depends on state that can change afterwards (such as
        the drivers that are loaded) reimplements it to make the URL when it is shown (qore#7275)

        @return the safe URL to show

        @since ConnectionProvider 3.1
    */
    private string getShownUrl() {
        return safe_url;
    }

    #! Returns @ref True if a header name is considered sensitive for redaction
    /** @param name the header name, matched without regard to case
        @param extra optional set of additional lower-case sensitive header names

        @return @ref True if the header value must be redacted in connection information or diagnostics

        @since ConnectionProvider 3.1
    */
    static bool isSensitiveHeader(string name, *hash<string, bool> extra) {
        string lname = name.lwr();
        # Keep this parse-time regex literal in sync with SensitiveHeaderPattern for performance
        return SensitiveHeaders{lname} || extra{lname} || (lname =~ /token|secret|api-?key|password|auth/);
    }

    #! Returns a byte string: a string in ISO-8859-1 that holds the given bytes, one character per byte
    /** Byte strings compare, search and slice by bytes in constant time per position, and keep \c NUL bytes
    */
    private:internal static string byteString(data d) {
        return binary_to_string(binary(d), "ISO-8859-1");
    }

    #! Returns the one-character byte strings of the byte values 0 - 255
    private:internal static list<string> makeByteChars() {
        return map binary_to_string(parse_hex_string(sprintf("%02x", $1)), "ISO-8859-1"), xrange(256);
    }

    #! Returns the hexadecimal digit values of the byte values 0 - 255 (-1 for a byte that is not a digit)
    private:internal static list<int> makeHexValues() {
        return map ($1 >= 0x30 && $1 <= 0x39)
            ? $1 - 0x30
            : (($1 >= 0x41 && $1 <= 0x46)
                ? $1 - 0x37
                : (($1 >= 0x61 && $1 <= 0x66) ? $1 - 0x57 : -1)), xrange(256);
    }

    #! Returns the kinds of the byte values 0 - 255 (see byte_kind)
    private:internal static list<int> makeByteKinds() {
        list<int> hex = AbstractConnection::makeHexValues();
        return map hex[$1] >= 0
            ? 1
            : (($1 & 0xc0) == 0x80
                ? 2
                : (($1 == 0x25 || $1 == 0xc0 || $1 == 0xc1 || $1 == 0xe0 || $1 == 0xf0) ? 3 : 0)), xrange(256);
    }

    #! Returns the shortest UTF-8 bytes of a code point (surrogates as their 3-byte form)
    private:internal static list<int> utf8CodePoint(int cp) {
        if (cp < 0x80) {
            return (cp,);
        }
        if (cp < 0x800) {
            return (0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
        }
        if (cp < 0x10000) {
            return (0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
        }
        return (0xf0 | (cp >> 18), 0x80 | ((cp >> 12) & 0x3f), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
    }

    #! Returns the bytes of a URL component with each valid \c %HH escape decoded once; never throws
    /** Linear in the size of the component; an invalid escape is kept as it is
    */
    private:internal static binary percentDecodeOnce(string s) {
        string bs = byteString(s);
        string out = byteString(binary());
        int n = bs.size();
        int p = 0;
        while (p < n) {
            int q = bs.find("%", p);
            if (q < 0) {
                out += bs.substr(p);
                break;
            }
            if (q > p) {
                out += bs.substr(p, q - p);
            }
            int h0 = q + 1 < n ? hex_val[ord(bs, q + 1)] : -1;
            int h1 = q + 2 < n ? hex_val[ord(bs, q + 2)] : -1;
            if (h0 >= 0 && h1 >= 0) {
                out += byte_chars[(h0 << 4) | h1];
                p = q + 3;
            } else {
                out += byte_chars[0x25];
                p = q + 1;
            }
        }
        return binary(out);
    }

    #! Returns the normal form of a byte string: every percent escape decoded and every overlong UTF-8 form folded
    /** The result is the byte string that decoding \c %HH and \c %uXXXX escapes (a \c %uXXXX escape gives the UTF-8
        bytes of its code point, and a surrogate pair gives its 4-byte form) and folding overlong 2-, 3- and 4-byte
        UTF-8 forms to their shortest form, again and again until none is left, gives.  Each of these rewrites
        replaces a sequence that no other rewrite overlaps, so the order does not matter and the normal form is
        unique: any number of encoding passes, at any depth per byte, reduce to the same bytes.

        Runs in time linear in the size of \a bs: the bytes go onto a stack once, each rewrite at the top of the stack
        removes at least one byte from it, and runs of bytes that cannot take part in a rewrite are copied in one
        step.  A \c '%' followed by repeated \c "25" is reduced in one regular expression pass first.
    */
    private:internal static *string normalizeBytes(string bs) {
        # local references to the static tables
        list<int> hex_val = AbstractConnection::hex_val;
        list<int> byte_kind = AbstractConnection::byte_kind;
        list<string> byte_chars = AbstractConnection::byte_chars;
        int n = bs.size();
        bool has_pct = bs.find("%") >= 0;
        bool has_lead = bs.find(byte_chars[0xc0]) >= 0 || bs.find(byte_chars[0xc1]) >= 0
            || bs.find(byte_chars[0xe0]) >= 0 || bs.find(byte_chars[0xf0]) >= 0;
        if (!has_pct && !has_lead) {
%ifdef QoreDebug
            AbstractConnection::addRedactionOps(n);
%endif
            return bs;
        }
        int ops = n;
        # the bytes and rewrites handled one at a time
        int steps = 0;
        if (bs.find("%25") >= 0) {
            # each "%25" after a '%' reduces to the '%'
            bs = regex_subst(bs, "%(?:25)+", "%", RE_Global);
            n = bs.size();
            ops += n;
        }
        list<string> starts = has_lead
            ? (byte_chars[0x25], byte_chars[0xc0], byte_chars[0xc1], byte_chars[0xe0], byte_chars[0xf0])
            : (byte_chars[0x25],);
        int ns = starts.size();
        # the next position of each starting byte at or after p (-2: not searched yet, -1: none)
        list<int> next = (-2, -2, -2, -2, -2);
        string done = byteString(binary());
        # the top of the stack: the bytes that can still take part in a rewrite
        list<int> act = ();
        int p = 0;
        int q = -1;
        while (p < n) {
            if (q < p) {
                q = n;
                for (int i = 0; i < ns; ++i) {
                    int x = next[i];
                    if (x != -1 && x < p) {
                        x = bs.find(starts[i], p);
                        next[i] = x;
                    }
                    if (x >= 0 && x < q) {
                        q = x;
                    }
                }
            }
            int b = ord(bs, p);
            if (p < q) {
                # a rewrite that the next byte takes part in starts in the last 5 bytes of the stack
                int l = act.size();
                bool live = False;
                for (int i = l - 1; i >= 0 && i >= l - 5; --i) {
                    if (byte_kind[act[i]] == 3) {
                        live = True;
                        break;
                    }
                }
                if (!live) {
                    # no rewrite reaches into the run before q: it is final, and so is the stack
                    foreach int c in (act) {
                        done += byte_chars[c];
                    }
                    ops += l + 1;
                    act = ();
                    done += bs.substr(p, q - p);
                    p = q;
                    continue;
                }
                ++p;
            } else if (b == 0x25 && p + 2 < n && hex_val[ord(bs, p + 1)] >= 0 && hex_val[ord(bs, p + 2)] >= 0) {
                # an escape in the input: only this '%' can start a rewrite with these bytes
                b = (hex_val[ord(bs, p + 1)] << 4) | hex_val[ord(bs, p + 2)];
                p += 3;
                ++ops;
            } else if (b == 0x25 && p + 5 < n && (ord(bs, p + 1) == 0x75 || ord(bs, p + 1) == 0x55)
                    && hex_val[ord(bs, p + 2)] >= 0 && hex_val[ord(bs, p + 3)] >= 0
                    && hex_val[ord(bs, p + 4)] >= 0 && hex_val[ord(bs, p + 5)] >= 0) {
                int cp = (hex_val[ord(bs, p + 2)] << 12) | (hex_val[ord(bs, p + 3)] << 8)
                    | (hex_val[ord(bs, p + 4)] << 4) | hex_val[ord(bs, p + 5)];
                p += 6;
                ++ops;
                if (cp < 0x80) {
                    b = cp;
                } else {
                    list<int> u = AbstractConnection::codePointBytes(\act, cp);
                    # only the last byte can end a rewrite
                    b = pop u;
                    act += u;
                }
            } else {
                ++p;
            }
            push act, b;
            ++ops;
            if (++steps > MaximumHeaderDecodeSteps) {
%ifdef QoreDebug
                AbstractConnection::addRedactionOps(ops);
%endif
                return;
            }
            # apply the rewrites that end at the top of the stack
            while (byte_kind[b]) {
                int l = act.size();
                if (byte_kind[b] == 1) {
                    int h3 = hex_val[b];
                    if (l >= 3 && act[l - 3] == 0x25 && hex_val[act[l - 2]] >= 0) {
                        b = (hex_val[act[l - 2]] << 4) | h3;
                        pop act;
                        pop act;
                        pop act;
                        push act, b;
                        ++ops;
                        ++steps;
                        continue;
                    }
                    if (l >= 6 && act[l - 6] == 0x25 && (act[l - 5] == 0x75 || act[l - 5] == 0x55)
                            && hex_val[act[l - 4]] >= 0 && hex_val[act[l - 3]] >= 0 && hex_val[act[l - 2]] >= 0) {
                        int cp = (hex_val[act[l - 4]] << 12) | (hex_val[act[l - 3]] << 8)
                            | (hex_val[act[l - 2]] << 4) | h3;
                        for (int i = 0; i < 6; ++i) {
                            pop act;
                        }
                        list<int> u = AbstractConnection::codePointBytes(\act, cp);
                        b = pop u;
                        act += u;
                        push act, b;
                        ++ops;
                        ++steps;
                        continue;
                    }
                    break;
                }
                if (byte_kind[b] == 2 && l >= 2) {
                    int b2 = act[l - 2];
                    int cp = -1;
                    int len;
                    if (b2 == 0xc0 || b2 == 0xc1) {
                        cp = ((b2 & 0x1f) << 6) | (b & 0x3f);
                        len = 2;
                    } else if (l >= 3 && act[l - 3] == 0xe0 && b2 >= 0x80 && b2 <= 0x9f) {
                        cp = ((b2 & 0x3f) << 6) | (b & 0x3f);
                        len = 3;
                    } else if (l >= 4 && act[l - 4] == 0xf0 && act[l - 3] >= 0x80 && act[l - 3] <= 0x8f
                            && byte_kind[b2] == 2) {
                        cp = ((act[l - 3] & 0x3f) << 12) | ((b2 & 0x3f) << 6) | (b & 0x3f);
                        len = 4;
                    }
                    if (cp >= 0) {
                        for (int i = 0; i < len; ++i) {
                            pop act;
                        }
                        list<int> u = AbstractConnection::utf8CodePoint(cp);
                        b = pop u;
                        act += u;
                        push act, b;
                        ++ops;
                        ++steps;
                        continue;
                    }
                }
                break;
            }
        }
        foreach int c in (act) {
            done += byte_chars[c];
        }
        ops += act.size();
%ifdef QoreDebug
        AbstractConnection::addRedactionOps(ops);
%endif
        return done;
    }

    #! Returns the UTF-8 bytes of a code point from a \c %uXXXX escape for the top of a stack of bytes
    /** A low surrogate after the 3-byte form of a high surrogate at the top of \a act removes that form and gives the
        4-byte form of the pair
    */
    private:internal static list<int> codePointBytes(reference<list<int>> act, int cp) {
        int l = act.size();
        if (cp >= 0xdc00 && cp <= 0xdfff && l >= 3 && act[l - 3] == 0xed && act[l - 2] >= 0xa0
                && act[l - 2] <= 0xaf && (act[l - 1] & 0xc0) == 0x80) {
            int hi = 0xd000 | ((act[l - 2] & 0x3f) << 6) | (act[l - 1] & 0x3f);
            cp = 0x10000 + ((hi - 0xd800) << 10) + (cp - 0xdc00);
            pop act;
            pop act;
            pop act;
        }
        return AbstractConnection::utf8CodePoint(cp);
    }

%ifdef QoreDebug
    #! Adds to the count of normalization steps of header redaction (see dbgTakeHeaderRedactionOps())
    private:internal static addRedactionOps(int ops) {
        AutoLock al(dbg_redaction_ops_lock);
        dbg_redaction_ops += ops;
    }

    #! @cond nodoc
    #! Returns the steps that the normalization of header values for redaction took since the last call, and resets the count; a debug build only
    /** For tests: the count is process-wide; each byte that the normalization handles on its own, each rewrite and
        each byte copied in a run counts one step
    */
    static int dbgTakeHeaderRedactionOps() {
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_redaction_ops;
        dbg_redaction_ops = 0;
        return rv;
    }
    #! @endcond
%endif

    #! Returns the canonical byte forms of a secret
    /** Returns a hash with \c eight: the distinct single-byte-unit forms (the native bytes, the UTF-8 bytes, and the
        ISO-8859-1 bytes where representable) and \c le and \c be: the UTF-16LE and UTF-16BE bytes where the secret
        converts; never throws
    */
    private:internal static hash<auto> canonicalForms(string s) {
        list<binary> eight = ();
        hash<string, bool> seen = {};
        code add = sub (binary b) {
            string k = make_base64_string(b);
            if (!seen{k}) {
                seen{k} = True;
                push eight, b;
            }
        };
        add(binary(s));
        foreach string enc in (("UTF-8", "ISO-8859-1")) {
            if (s.encoding() != enc) {
                try {
                    add(binary(convert_encoding(s, enc)));
                } catch () {
                    # not representable in this encoding
                }
            }
        }
        *binary le;
        *binary be;
        try {
            le = binary(convert_encoding(s, "UTF-16LE"));
            be = binary(convert_encoding(s, "UTF-16BE"));
        } catch () {
            # the native bytes are not valid in their encoding
        }
        return {"eight": eight, "le": le, "be": be};
    }

    #! Returns the canonical byte forms of a secret given as bytes in an unknown encoding (read as ISO-8859-1)
    private:internal static hash<auto> canonicalBytesForms(binary b) {
        return AbstractConnection::canonicalForms(binary_to_string(b, "ISO-8859-1"));
    }

    #! Returns @ref True if a header value, or any element or value it holds, equals or contains a secret's form
    /** Checks string values by their native and UTF-8 bytes, int, float, number and boolean values by their string
        form, binary values by their bytes, and list and hash values element by element.  Each byte form is compared
        as it is, in its normal form (see normalizeBytes()), and in its normal form with \c '+' read as a space,
        against each form of the secrets (see collectHeaderRedactionContext(), which also adds the normal forms of
        the secrets' forms): a form equal to the value, or of at least @ref MinimumRedactedSecretLength bytes and
        found in the value, matches.  Never throws.
    */
    private:internal static bool headerValueContainsSecret(auto val, *list<string> forms) {
        if (!forms) {
            return False;
        }
        switch (val.typeCode()) {
            case NT_LIST: {
                foreach auto elem in (val) {
                    if (headerValueContainsSecret(elem, forms)) {
                        return True;
                    }
                }
                return False;
            }
            case NT_HASH: {
                foreach auto elem in (val.iterator()) {
                    if (headerValueContainsSecret(elem, forms)) {
                        return True;
                    }
                }
                return False;
            }
            case NT_BINARY:
                return AbstractConnection::bytesContainSecret(byteString(val), forms);
            case NT_STRING: {
                string s = val;
                if (AbstractConnection::bytesContainSecret(byteString(s), forms)) {
                    return True;
                }
                if (s.encoding() != "UTF-8") {
                    try {
                        return AbstractConnection::bytesContainSecret(byteString(convert_encoding(s, "UTF-8")),
                            forms);
                    } catch () {
                        # the native bytes were checked
                    }
                }
                return False;
            }
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BOOLEAN:
                return AbstractConnection::bytesContainSecret(byteString(string(val)), forms);
        }
        return False;
    }

    #! Returns @ref True if a byte string, its normal form or its normal form with '+' as space holds a secret's form
    private:internal static bool bytesContainSecret(string bs, list<string> forms) {
        if (!bs.size()) {
            return False;
        }
        list<string> cands = (bs,);
        *string norm = normalizeBytes(bs);
        if (!exists norm) {
            # fail closed: the value needs more work than a header value is given
            return True;
        }
        if (norm != bs) {
            push cands, norm;
        }
        if (norm.find("+") >= 0) {
            push cands, replace(norm, "+", " ");
        }
        foreach string cand in (cands) {
            foreach string form in (forms) {
                if (cand == form || (form.size() >= MinimumRedactedSecretLength && cand.find(form) >= 0)) {
                    return True;
                }
            }
        }
        return False;
    }

    #! Returns the strict percent form of bytes: every byte except ASCII letters, digits and \c "-._~" as \c %HH
    private:internal static string percentForm(binary b) {
        string rv = "";
        for (int i = 0; i < b.size(); ++i) {
            int c = b[i];
            if ((c >= 0x30 && c <= 0x39) || (c >= 0x41 && c <= 0x5a) || (c >= 0x61 && c <= 0x7a) || c == 0x2d
                    || c == 0x2e || c == 0x5f || c == 0x7e) {
                rv += chr(c);
            } else {
                rv += sprintf("%%%02X", c);
            }
        }
        return rv;
    }

    #! Collects the byte forms of the sensitive option values and the extra sensitive header names
    /** The forms of each secret are built from each of its canonical byte forms (see canonicalForms()): the bytes,
        their padded, unpadded and URL-safe base64 forms and their strict percent form; for each password, the
        base64 forms of \c "user:password" for each pair of a username form and a password form, from the option
        and URL values and from the bytes of their percent-decoded URL values; and the normal form of each form
        and its normal form with \c '+' read as a space (see normalizeBytes()).  All forms are byte strings (see
        byteString()); never throws.
    */
    private:internal static hash<auto> collectHeaderRedactionContext(hash<ConnectionSchemeInfo> scheme,
            *hash<auto> opts, *hash<auto> self_opts, *hash<auto> orig_opts, *hash<auto> urlh) {
        list<string> forms = ();
        hash<string, bool> seen_forms = {};
        code add_form = sub (string bs) {
            if (!bs.size()) {
                return;
            }
            if (bs.encoding() != "ISO-8859-1") {
                bs = byteString(bs);
            }
            foreach string f in ((bs, normalizeBytes(bs) ?? bs)) {
                foreach string g in ((f, replace(f, "+", " "))) {
                    string k = make_base64_string(binary(g));
                    if (!seen_forms{k}) {
                        seen_forms{k} = True;
                        push forms, g;
                    }
                }
            }
        };
        code add_bytes = sub (binary b) {
            if (!b.size()) {
                return;
            }
            add_form(byteString(b));
            string b64 = make_base64_string(b);
            add_form(b64);
            # unpadded standard base64 and unpadded base64url ('-' and '_' instead of '+' and '/')
            string unpadded = regex_subst(b64, "=+$", "");
            add_form(unpadded);
            add_form(replace(replace(unpadded, "+", "-"), "/", "_"));
            add_form(percentForm(b));
        };
        code add_canonical = sub (hash<auto> cf) {
            map add_bytes($1), cf.eight;
            if (exists cf.le) {
                add_bytes(cf.le);
            }
            if (exists cf.be) {
                add_bytes(cf.be);
            }
        };
        code add_secret = sub (auto v) {
            if (v.typeCode() == NT_STRING && v.val()) {
                add_canonical(canonicalForms(v));
            }
        };

        # the canonical forms of each distinct password and username
        list<hash<auto>> passwords = ();
        hash<string, bool> seen_pw = {};
        code add_password = sub (hash<auto> cf) {
            string k = make_base64_string(cf.eight[0]);
            if (!seen_pw{k}) {
                seen_pw{k} = True;
                add_canonical(cf);
                push passwords, cf;
            }
        };
        code add_password_value = sub (auto v) {
            if (v.typeCode() == NT_STRING && v.val()) {
                add_password(canonicalForms(v));
            }
        };

        foreach hash<auto> opt_info in (scheme.options.pairIterator()) {
            if (!opt_info.value.sensitive) {
                continue;
            }
            string k = opt_info.key;
            if (k == "password") {
                add_password_value(opts{k});
                add_password_value(self_opts{k});
                add_password_value(orig_opts{k});
            } else {
                add_secret(opts{k});
                add_secret(self_opts{k});
                add_secret(orig_opts{k});
            }
        }
        if (urlh.password.typeCode() == NT_STRING && urlh.password.val()) {
            add_password_value(urlh.password);
            # the password that a client sends: the URL value decoded once, in its own encoding if it is valid UTF-8
            # and as bytes otherwise
            try {
                add_password_value(decode_url(urlh.password));
            } catch () {
                add_password(canonicalBytesForms(percentDecodeOnce(urlh.password)));
            }
        }

        if (passwords) {
            list<hash<auto>> usernames = ();
            hash<string, bool> seen_user = {};
            code add_user = sub (hash<auto> cf) {
                string k = make_base64_string(cf.eight[0]);
                if (!seen_user{k}) {
                    seen_user{k} = True;
                    push usernames, cf;
                }
            };
            code add_user_value = sub (auto u) {
                if (u.typeCode() == NT_STRING && u.val()) {
                    add_user(canonicalForms(u));
                }
            };
            if (urlh.username.typeCode() == NT_STRING && urlh.username.val()) {
                add_user_value(urlh.username);
                try {
                    add_user_value(decode_url(urlh.username));
                } catch () {
                    add_user(canonicalBytesForms(percentDecodeOnce(urlh.username)));
                }
            }
            foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
                if (src) {
                    add_user_value(src.username);
                }
            }
            # the Basic credentials "user:password" for each pair of forms of the same unit size
            hash<string, bool> seen_pair = {};
            code add_pair = sub (binary pair) {
                string k = make_base64_string(pair);
                if (!seen_pair{k}) {
                    seen_pair{k} = True;
                    add_bytes(pair);
                }
            };
            foreach hash<auto> u in (usernames) {
                foreach hash<auto> pw in (passwords) {
                    foreach binary ub in (u.eight) {
                        foreach binary pb in (pw.eight) {
                            add_pair(ub + <3a> + pb);
                        }
                    }
                    if (exists u.le && exists pw.le) {
                        add_pair(u.le + <3a00> + pw.le);
                    }
                    if (exists u.be && exists pw.be) {
                        add_pair(u.be + <003a> + pw.be);
                    }
                }
            }
        }

        hash<string, bool> extra_headers = {};
        foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
            if (src && src.token_api_key_header.typeCode() == NT_STRING && src.token_api_key_header.val()) {
                extra_headers{src.token_api_key_header.lwr()} = True;
            }
        }
        return {
            "sensitive_values": forms,
            "extra_headers": extra_headers,
        };
    }

    #! Redacts credential values carried in header options declared by the connection scheme
    private:internal static *hash<auto> redactHeaderOptions(*hash<auto> opts, list<string> header_opts,
            *hash<string, bool> extra_headers, *list<string> sensitive_values) {
        if (!opts) {
            return opts;
        }
        foreach string hdr_opt in (header_opts) {
            if (!opts.hasKey(hdr_opt) || !exists opts{hdr_opt}) {
                continue;
            }
            auto raw = opts{hdr_opt};
            if (raw.typeCode() == NT_STRING) {
                if (!raw.val()) {
                    continue;
                }
                try {
                    auto parsed = parse_to_qore_value(raw);
                    if (parsed.typeCode() == NT_HASH) {
                        raw = parsed;
                    } else {
                        opts{hdr_opt} = "<redacted>";
                        continue;
                    }
                } catch () {
                    opts{hdr_opt} = "<redacted>";
                    continue;
                }
            }
            if (raw.typeCode() == NT_HASH) {
                hash<auto> safe_hdrs = {};
                foreach hash<auto> i in (raw.pairIterator()) {
                    if (isSensitiveHeader(i.key, extra_headers)
                            || headerValueContainsSecret(i.value, sensitive_values)) {
                        safe_hdrs{i.key} = "<redacted>";
                    } else {
                        safe_hdrs{i.key} = i.value;
                    }
                }
                opts{hdr_opt} = safe_hdrs;
            }
        }
        return opts;
    }

    #! Returns the options of the connection without the values of its sensitive options
    /** Used for the information (getInfo() without the \c with_passwords option) and the ping results of the
        connection: the base implementation removes the options that the connection scheme declares sensitive and, for
        schemes that declare \c headers or \c ping_headers, redacts credential header values in those options
        (qore#7017, qore#7070, qore#8619): a header value of any type is redacted if it holds a sensitive value in
        any encoding or spelling, and a value that needs more decoding work than a header value is given is redacted
        too; a connection whose options can hold credentials that its scheme does not declare reimplements it, and
        calls the base implementation to remove the declared ones

        @param opts the options of the connection

        @return the options to show

        @since ConnectionProvider 3.1
    */
    private *hash<auto> getSafeOptions(*hash<auto> opts) {
        hash<ConnectionSchemeInfo> scheme = getConnectionSchemeInfo();
        list<string> present_hdr_opts = ();
        if (opts) {
            foreach string hdr_opt in (HeaderOptionNames) {
                if (scheme.options.hasKey(hdr_opt) && exists opts{hdr_opt}) {
                    push present_hdr_opts, hdr_opt;
                }
            }
        }
        *hash<auto> ctx;
        if (present_hdr_opts) {
            ctx = AbstractConnection::collectHeaderRedactionContext(scheme, opts, self.opts, orig_opts, urlh);
        }
        map remove opts{$1.key}, scheme.options.pairIterator(), $1.value.sensitive;
        if (present_hdr_opts) {
            opts = AbstractConnection::redactHeaderOptions(opts, present_hdr_opts, ctx.extra_headers,
                ctx.sensitive_values);
        }
        return opts;
    }

    #! Returns a @ref ConnectionDataInfo hash of information about the connection
    /** @param opts connection information options; options are connection-specific; the only universal option is
        \c with_passwords: if @ref True, then passwords are returned in the info hash

        @return a @ref ConnectionDataInfo hash of information about the connection

        @note All the information in this hash is data; some info in the output of @ref getInfo() may be objects

        @since ConnectionProvider 2.0
    */
    hash<ConnectionDataInfo> getInfoAsData(*hash<auto> opts) {
        hash<ConnectionInfo> h = getInfo(opts);
        hash<ConnectionDataInfo> rv = cast<hash<ConnectionDataInfo>>(h - "dataprovider_subtypes");
        foreach hash<auto> i in (h.dataprovider_subtypes.pairIterator()) {
            foreach hash<auto> j in (i.value.pairIterator()) {
                rv.dataprovider_subtypes{i.key}{j.key}.type = map $1.getName(), j.value.type;
            }
        }
        return rv;
    }

    #! Returns a list of connection-defined features
    /** @since ConnectionProvider 1.10
    */
    *hash<string, bool> getFeatures() {
        return getFeaturesImpl();
    }

    #! Returns connection info plus any extended information returned by the connection
    /** The default implementation in the base class returns the same value as getInfo(\c *hash&lt;auto&gt;)

        @param opts connection information options; options are connection-specific; the only universal option is
        \c with_passwords: if @ref True, then passwords are returned in the info hash

        @return Connection info plus any extended information returned by the connection

        @note Some of the information in this hash may be non-serializable objects, for a method that returns only
        serializable information about the connection, see @ref getExtendedInfoAsData()

        @since ConnectionProvider 1.5
    */
    hash<auto> getExtendedInfo(*hash<auto> opts) {
        # ensure hash<auto> for the return type
        hash<auto> h += getInfo(opts);
        return h;
    }

    #! Returns connection info plus any extended information returned by the connection
    /** The default implementation in the base class returns the same value as getInfoAsData(\c *hash&lt;auto&gt;)

        @param opts connection information options; options are connection-specific; the only universal option is
        \c with_passwords: if @ref True, then passwords are returned in the info hash

        @return Connection info plus any extended information returned by the connection

        @note All the information in this hash is data; some info in the output of @ref getExtendedInfo() may be objects

        @since ConnectionProvider 2.0
    */
    hash<auto> getExtendedInfoAsData(*hash<auto> opts) {
        # ensure hash<auto> for the return type
        hash<auto> h += getInfoAsData(opts);
        return h;
    }

    #! returns a @ref ConfigInfo hash of static configuration information about the connection
    /** @returns a @ref ConfigInfo hash of static configuration information about the connection
    */
    hash<ConfigInfo> getConfigHash() {
        return cast<hash<ConfigInfo>>(self{"name", "desc", "url", "opts"});
    }

    #! Returns a default ConnectionSchemeInfo hash
    hash<ConnectionSchemeInfo> getConnectionSchemeInfo() {
        return getConnectionSchemeInfoImpl();
    }

    #! Override in subclasses to return a native ConnectionSchemeInfo hash
    hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        hash<string, hash<ConnectionOptionInfo>> options;
        *hash<auto> opt = getOptions();
        if (opt) {
            *hash<auto> def = getDefaultOptions();
            options = map {
                $1.key: <ConnectionOptionInfo>{
                    "display_name": $1.key,
                    "short_desc": DefaultDescription,
                    "type": "any",
                    "desc": DefaultDescription,
                    "default_value": def{$1.key},
                },
            }, opt.pairIterator();
        }
        string cname = self.className();
        string desc = sprintf("%s connection", cname);
        return <ConnectionSchemeInfo>{
            "display_name": sprintf("%s connection", cname),
            "short_desc": desc,
            "desc": desc,
            "cls": Class::getClass(self),
            "options": options,
            "schemes": {
                getType(): True,
            },
        };
    }

    #! returns static / initialization options
    *hash<auto> getOptions() {
    }

    #! returns runtime options
    *hash<auto> getRuntimeOptions() {
    }

    #! returns default options
    *hash<auto> getDefaultOptions() {
    }

    #! returns options for saving the connection's configuration information
    *hash<auto> getRealOptions() {
        return orig_opts;
    }

    #! returns options for creating a new connection
    *hash<auto> getConnectionOptions(*hash<auto> rtopts) {
        return orig_opts + rtopts;
    }

    #! returns the underlying connection object
    /** calls @ref getImpl() to actually acquire the connection object

        With \a connect @ref True "True", a connection that is made marks the connection up (@ref up is set to
        @ref True "True" and @ref status to \c "OK") unless the last ping failed, and one that cannot be made sets
        @ref status to its error without marking the connection down; see @ref up

        @since %ConnectionProvider 3.1 a connection that is made marks the connection up
    */
    object get(bool connect = True, *hash<auto> rtopts) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the HTTP client that the connection creates for restricted code that was lent the connection is the
        # creator's, bound to its target (qore#7262); a caller that is not restricted takes a proof of its own, so no
        # restricted code that runs while it calls (a callback, for example) can take the connection's
        *HttpClientIo::HttpClientCreatorProofGrant grant;
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            # a client that the connection's code creates from its members, which the restricted code can change,
            # connects only to the target that the connection's creator gave (qore#7262)
            checkLentClientTarget();
            if (creator_proof) {
                grant = creator_proof.grantNext();
            }
        }
        # the object that the client is created from: the connection itself, or for restricted code that was lent it,
        # a private copy with its creator's target (see getLentTargetSource(); qore#7327)
        AbstractConnection src = getLentTargetSource(rtopts);
        if (!connect) {
            object o = src.getImpl(False, rtopts);
            postProcess(o);
            return o;
        }

        on_exit
            last_check = now_us();

        # issue #4852: a connection that cannot be made does not mark the connection down; only a failed ping does

        try {
            object o = src.getImpl(True, rtopts);
            postProcess(o);
            # issue #7236: a connection made with the connection proves that it is up
            handleConnected();
            return o;
        } catch (hash<ExceptionInfo> ex) {
            setErrorStatus(ex);
            rethrow;
        }
    }

    #! returns an async-I/O-capable connection object
    /** Calls @ref getAsyncImpl() to acquire a connection object that uses non-blocking,
        multiplexed I/O (e.g., HTTP/2, HTTP/3, or HTTP/1.1 via \c HttpClientIo).

        @param connect if @ref True "True" then the connection should be returned connected
        @param rtopts runtime options for connection acquisition

        @return the async-I/O-capable connection object

        @throw CONNECTION-ASYNC-UNSUPPORTED if the connection type does not support async I/O
        (the base class implementation throws this; subclasses override @ref getAsyncImpl()
        to provide the async variant)
        @throw PERMISSION-DENIED the async client is, or creates, an \c HttpClientIo connection manager (the async
        clients of HTTP and REST connections, for example), and the calling code is a restricted borrower of the
        connection, that is it is restricted from the \c NETWORK functional domain, or a sandbox that refuses
        uncontrolled APIs governs it and it is not the program of the connection's creator: the manager is the
        creator's, bound to the creator's target, so the borrower never owns what the connection's options give it
        (the proxy credentials, the cookies, the client's options), and the connection's current target and proxy must
        be the creator's (qore#7262, qore#7862)

        @since ConnectionProvider 2.2

        @see getAsyncImpl()
    */
    object getAsync(bool connect = True, *hash<auto> rtopts) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the HTTP client that the connection creates for restricted code that was lent the connection is the
        # creator's, bound to its target (qore#7262); a caller that is not restricted takes a proof of its own, so no
        # restricted code that runs while it calls (a callback, for example) can take the connection's
        *HttpClientIo::HttpClientCreatorProofGrant grant;
        if (isRestrictedBorrower()) {
            # the connection's members, which the borrower can change, name the target that the async client is created
            # for: it is the creator's, or the borrower would build its own client for another target with the
            # connection's options and own it (qore#7862)
            checkLentAsyncTarget();
            if (creator_proof) {
                grant = creator_proof.grantNext();
            }
        }
        # the client is created from the connection's members, which restricted code that was lent the connection can
        # change: for such code, from a private copy with its creator's target (see getLentTargetSource(); qore#7327)
        AbstractConnection src = getLentTargetSource(rtopts);
        if (!connect) {
            object o = src.getAsyncImpl(False, rtopts);
            postProcess(o);
            watchFirstConnection(o);
            return o;
        }

        try {
            object o = src.getAsyncImpl(True, rtopts);
            postProcess(o);
            # issue #7236: an async object does not prove that the connection is up, as async objects connect on
            # demand (getAsyncImpl() of the HTTP, REST and FTP connections ignores "connect"), so it is no check of
            # the connection and changes neither its state nor last_check; its first connection does (qore#7274)
            watchFirstConnection(o);
            return o;
        } catch (hash<ExceptionInfo> ex) {
            last_check = now_us();
            setErrorStatus(ex);
            rethrow;
        }
    }

    #! Marks the connection up when the async client that getAsync() created was first connected
    /** An async HTTP or REST client connects on demand: when its first request is submitted on a connection, which is
        possible only on a connection that was made successfully (connected, and with the TLS handshake made for
        HTTPS), the connection is marked up as by @ref get() with \a connect @ref True "True": @ref up is set to
        @ref True "True" and @ref status to \c "OK", unless a failed ping marked the connection down (issue #4852),
        and @ref last_check is set.  A client that cannot connect (a closed port, a refused certificate) changes
        nothing.  The result of the request is not considered: liveness by the response of a request is the job of a
        ping (qore#7274).

        @param o the object created by getAsyncImpl(); objects that do not support it are left as they are
    */
    private:internal watchFirstConnection(object o) {
        code<nothing()> cb = sub () {
            last_check = now_us();
            handleConnected();
        };
        if (o instanceof HttpClientIo::HttpClientConnectionManager) {
            cast<HttpClientIo::HttpClientConnectionManager>(o).setFirstConnectionCallback(cb, creator_proof);
        } else if (o.hasCallableMethod("setFirstConnectionCallback")) {
            call_object_method(o, "setFirstConnectionCallback", cb, creator_proof);
        }
    }

    #! Calls the default post-processing code, if any, with the object created (see setPostProcessing())
    private:internal postProcess(object o) {
        # read here, as the code that the host set is used for every caller
        *code pp = ConnectionPostProcessing::callback ?? post_processing;
        if (pp) {
            pp(self, o);
        }
    }

    #! this method is called when parsing connection file definitions from text files when loading into the database
    /** reimplement this method in subclasses to parse the option hash as set from a text file if needed (for special
        option formats, etc)
    */
    parseTextOptions() {
    }

    #! returns all tags associated with the connection
    hash<auto> getTags() {
        return tags;
    }

    #! returns the value of the given tag or @ref nothing if not present
    auto getTag(string tag) {
        return tags{tag};
    }

    #! returns the value of the given tag or throws an exception if the tag is not set with a value
    /** @throw TAG-ERROR the given tag is not set on the connection
    */
    auto getTagEx(string tag) {
        auto rv = tags{tag};
        if (!exists rv) {
            throw "TAG-ERROR", sprintf("tag %y is not set on connection %y", tag, name);
        }
        return rv;
    }

    #! returns @ref True if the connection returns a data provider with the \c getDataProvider() method
    /** @return @ref True if the connection returns a data provider with the \c getDataProvider() method

        This base class method returns @ref False; to support the data provider API, override this method in child
        classes

        @see @ref getDataProvider()

        @since ConnectionProvider 1.3
    */
    bool hasDataProvider() {
        return False;
    }

    #! returns a data provider object for this connection, if supported
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported

        @throw DATA-PROVIDER-ERROR this object does not support the data provider API

        This base class method throws a \c DATA-PROVIDER-ERROR exception by default; to support the data provider
        API, override this method in child classes

        @see hasDataProvider()

        @since
        - ConnectionProvider 1.3
        - ConnectionProvider 2.0 added the optional \c constructor_options argument
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        throw "DATA-PROVIDER-ERROR", sprintf("%y connections do not support the data provider API", getType());
    }

    #! Returns a data provider object for the connection and subtype passed as an argument
    /** @param subtype the subtype of data provider supported, in case the connection can return multiple data providers
        @param constructor_options any additional constructor options required by the data provider

        @return a data provider object for the connection and subtype passed as an argument

        @throw DATA-PROVIDER-ERROR this object does not support the data provider API or the given subtype is not valid

        @see
        - hasDataProvider()
        - getDataProviderSubtypes()

        @since ConnectionProvider 2.0
    */
    AbstractDataProvider getDataProvider(string subtype, *hash<auto> constructor_options) {
        if (subtype == getType()) {
            return getDataProvider(constructor_options);
        }
        # the data provider's client is created from the connection's members (qore#7327)
        return getLentDataProviderSource(constructor_options).getDataProviderImpl(subtype, constructor_options);
    }

    #! Returns a hash of data provider constructor option info, if applicable
    /** @return a hash of data provider constructor option info for the primary data provider, if applicable

        @since ConnectionProvider 2.0
    */
    *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptions() {
        return getDataProviderConstructorOptionsImpl();
    }

    #! Returns a hash of supported data provider subtypes and constructor option info
    /** @return a hash of supported data provider subtypes and constructor option info; top-level keys are data
        provider subtypes supported by this connection, values are hashes of data provider constructor option
        information

        @since ConnectionProvider 2.0
    */
    *hash<string, *hash<string, hash<DataProviderOptionInfo>>> getDataProviderSubtypes() {
        return getDataProviderSubtypesImpl();
    }

    #! returns @ref True if the connection supports the %Qore @ref Qore::Socket "Socket-based" polling API
    /** @return @ref True if the connection supports the polling API where multiple connections can be polled from a
        single thread

        This base class method returns @ref False; to support the new polling API, override this method in child
        classes

        @see
        - \c startPollConnect()

        @since ConnectionProvider 1.7
    */
    bool supportsPollingApi() {
        return False;
    }

    #! Called to start the connection polling operation
    /** Only called if the connection supports the polling API

        @param logger an optional logger interface for any object used for polling

        @return a socket poll operation object that will allow the connection goal to be reached with polling

        @see supportsPollingApi()

        @since ConnectionProvider 1.7
    */
    Qore::AbstractPollOperation startPollConnect(*Logger::LoggerInterface logger) {
        throw "UNSUPPORTED", sprintf("connection %y (%s) does not support the polling API", name, safe_url);
    }

    #! Returns an unconnected object for a non-blocking poll operation
    /** @return an unconnected object for a non-blocking poll operation

        @since ConnectionProvider 1.7.1
    */
    object getPollImpl() {
        # the client is handed to the caller as get()'s is: it is checked for code restricted from NETWORK (qore#7262)
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            checkLentClientTarget();
        }
        # the client is created from a private copy with the creator's target for restricted code (qore#7327)
        return getLentTargetSource().getImpl(False);
    }

    #! Returns @ref True if the connection supports the async request API
    /** This base class method returns @ref False; to support the async request API, override this method in child
        classes

        @see
        - \c startPollRequest()

        @since ConnectionProvider 3.0
    */
    bool supportsAsyncRequestApi() {
        return False;
    }

    #! Starts a non-blocking HTTP request on the connection
    /** Only called if the connection supports the async request API

        @param method the HTTP method (GET, POST, PUT, DELETE, PATCH, etc.)
        @param path the request path
        @param body the request body
        @param headers optional request headers
        @param logger an optional logger interface

        @return a poll operation for the async request

        @see supportsAsyncRequestApi()

        @since ConnectionProvider 3.0
    */
    Qore::AbstractPollOperation startPollRequest(string method, string path, auto body,
            *hash<auto> headers, *Logger::LoggerInterface logger) {
        throw "UNSUPPORTED", sprintf("connection %y (%s) does not support the async request API",
            name, safe_url);
    }

    #! Handles a successful ping operation on the connection
    /** Marks the connection up: sets @ref up to @ref True "True" and @ref status to \c "OK"

        @param delta the duration of the ping
    */
    handlePingSuccess(date delta) {
        setState(True, "OK", False);
    }

    #! Handles a failed ping operation on the connection
    /** Marks the connection down: sets @ref up to @ref False "False" and @ref status to the error

        @param delta the duration of the ping
        @param ex the exception that the ping raised
    */
    handlePingFailed(date delta, hash<ExceptionInfo> ex) {
        setState(False, sprintf("%s: %s", ex.err, ex.desc), True);
    }

    #! Handles a failed ping operation on the connection
    /** Marks the connection down: sets @ref up to @ref False "False" and @ref status to \a err

        @param delta the duration of the ping
        @param err the error string
    */
    handlePingFailed(date delta, string err) {
        setState(False, err, True);
    }

    #! Returns a ConnectionOptionInfo hash from a DataProviderOptionInfo hash
    static hash<ConnectionOptionInfo> getConnectionOptionInfo(hash<DataProviderOptionInfo> dinfo) {
        string type_str = dinfo.type[0].getBaseTypeName();
        type_str =~ s/<.*>//;
        return <ConnectionOptionInfo>{
            "display_name": dinfo.display_name,
            "short_desc": dinfo.short_desc,
            "desc": dinfo.desc,
            "sensitive": dinfo.sensitive,
            "allowed_values": dinfo.allowed_values,
            "allowed_values_creatable": dinfo.allowed_values_creatable,
            "default_value": dinfo.default_value,
            "example_value": dinfo.example_value,
            "required": dinfo.required,
            "readonly": dinfo.readonly,
            "disabled": dinfo.disabled,
            "preselected": dinfo.preselected,
            "has_dependents": dinfo.has_dependents,
            "depends_on": dinfo.depends_on,
            "on_change": dinfo.on_change,
            "type": type_str,
        };
    }

    #! Returns a hash of ConnectionOptionInfo hashes from a hash of DataProviderOptionInfo hashes
    static hash<string, hash<ConnectionOptionInfo>> getConnectionOptionInfo(
                hash<string, hash<DataProviderOptionInfo>> dinfo) {
        hash<string, hash<ConnectionOptionInfo>> rv;
        map rv{$1.key} = AbstractConnection::getConnectionOptionInfo($1.value),
            dinfo.pairIterator();
        return rv;
    }

    #! Returns the real URL for a connection URL
    static string getRealUrl(string url, hash<ConnectionSchemeInfo> info, string type) {
        string scheme = (url =~ x/^([^:]+)/)[0];
        *hash<auto> rmap = map {$1.value: $1.key}, info.base_scheme_map.pairIterator();
        if (*string real_scheme = rmap{scheme}) {
            return regex_subst(url, "^" + scheme, real_scheme);
        }
        bool ssl;
        # remove type if possible
        if (url.equalPartial(type)) {
            int len = type.length();
            # set SSL if the scheme ends in an "s" after the expected scheme
            ssl = url[len..len+3] == "s://";
        } else {
            ssl = (scheme =~ /s$/);
        }
        string targ = "http" + (ssl ? "s" : "");
        return regex_subst(url, "^" + scheme, targ);
    }

    #! Called by get() for code restricted from the NETWORK domain before the connection's client is created
    /** A connection class whose get() creates a client that connects outside the connection manager of HttpClientIo
        (a synchronous client) checks with checkLentNetworkTarget() the target and the proxy that the client is
        created for from the connection's members, which restricted code that was lent the connection can change;
        this implementation checks nothing (qore#7262)

        @throw PERMISSION-DENIED the target or the proxy is not the one that the connection's creator gave

        @since %ConnectionProvider 3.1
    */
    private checkLentClientTarget() {
    }

    #! Called by getAsync() for a restricted borrower before the connection's async client is created (qore#7862)
    /** A connection class whose async client is, or creates, an @ref HttpClientIo::HttpClientConnectionManager
        "HttpClientConnectionManager" checks with checkLentNetworkTarget() the target and the proxy that the client is
        created for from the connection's members, which a restricted borrower can change; this implementation checks
        nothing

        @throw PERMISSION-DENIED the target or the proxy is not the one that the connection's creator gave

        @since %ConnectionProvider 3.1
    */
    private checkLentAsyncTarget() {
    }

    #! Returns @ref True if the clients of the connection are bound to its creator's target by a rule of their own
    /** The clients of an HTTP-based connection are bound to the target of the connection's creator by its creator
        proof (see checkLentClientTarget()): restricted code that is lent the connection may change the members of
        the connection within that target.  Other connections are confined by checkLentTarget(); this implementation
        returns @ref False (qore#7327)

        @since %ConnectionProvider 3.1
    */
    private bool hasCreatorBoundClients() {
        return False;
    }

    #! Returns @ref True if the connection's clients are confined to its creator's target for the calling code
    /** That is if the calling code was lent the connection and is restricted from a functional domain that the
        connection's clients use (see getConnectionDomainsImpl()), and the clients are not bound to the creator's
        target by a rule of their own (see hasCreatorBoundClients(); qore#7327)
    */
    final private:internal bool isLentTargetConfined() {
        return !hasCreatorBoundClients() && SandboxManager::isLentToRestricted(getLentDomains());
    }

    #! Returns @ref True if the connection's file and location options are confined to its creator's for the caller
    /** That is if the clients of the connection are bound to its creator's target by a rule of their own (see
        hasCreatorBoundClients()), and the calling code was lent the connection and is restricted from the
        \c FILESYSTEM or \c NETWORK domain: all of FilePathOptions are confined, whether the connection's scheme
        declares them or not, as its clients take any of them from its options
    */
    final private:internal bool isLentFilePathConfined() {
        # a location option can also name a remote location, which the connection's module code reads apart from its
        # bound clients, so they are confined for code restricted from the NETWORK domain as well
        return hasCreatorBoundClients() && SandboxManager::isLentToRestricted(DOM_FILESYSTEM | DOM_NETWORK);
    }

    #! Returns @ref True if the calling code is a restricted borrower of the connection (qore#7862)
    /** That is if it is restricted from the \c NETWORK functional domain, or if a sandbox that refuses uncontrolled APIs
        governs it (see @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") and it is not the
        program of the connection's creator: restricted code that created the connection uses it as its own.  The client or
        the connection manager that the connection creates for a restricted borrower is the creator's, bound to the
        creator's target (see getAsync() and HttpClientIo::HttpClientCreatorProof), so the borrower never becomes the
        owner of the connection's secrets (the options of its client, the proxy credentials and the cookies of its
        manager)

        @since %ConnectionProvider 3.1
    */
    final private bool isRestrictedBorrower() {
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            return True;
        }
        if (!SandboxManager::isRestricted()) {
            return False;
        }
        *int caller = SandboxManager::getCallerProgramId();
        return !creator_proof || !exists caller || caller != creator_proof.getOwnerProgramId();
    }

    #! Returns the program id of the code that created the connection, if known (qore#7864)
    /** For the classes of the connection's own module family that hand the secrets of a client that they create for a
        restricted borrower to the creator (see isRestrictedBorrower())

        @since %ConnectionProvider 3.1
    */
    final private:hierarchy *int getCreatorProgramId() {
        return creator_proof ? creator_proof.getOwnerProgramId() : NOTHING;
    }

    #! Returns the functional domains that the code that is lent the connection is confined for
    /** The domains that its clients use (see getConnectionDomainsImpl()), and \c FILESYSTEM if its members can name
        files that its module code reads (see getFilePathOptions() and canUseFilePathsImpl())
    */
    final private:internal int getLentDomains() {
        return getConnectionDomainsImpl() | ((canUseFilePathsImpl() || getFilePathOptions()) ? DOM_FILESYSTEM : 0);
    }

    #! Returns the connection's options that name files that its module code reads
    /** The options of FilePathOptions that the connection's scheme declares
    */
    final private:internal *list<string> getFilePathOptions() {
        *hash<auto> o = getConnectionSchemeInfoImpl().options;
        return o ? keys o{FilePathOptions} : NOTHING;
    }

    #! Returns @ref True if the connection's members can name files that its module code reads otherwise
    /** For example in options of its URL; the options that name files (see FilePathOptions) need not be given.  This
        implementation returns @ref False; a connection class whose URL can name such files overrides it to return
        @ref True, so that code restricted from the \c FILESYSTEM domain that is lent a connection of the class uses it
        only with the members that its creator set

        @since %ConnectionProvider 3.1
    */
    private bool canUseFilePathsImpl() {
        return False;
    }

    #! Refuses code that was lent the connection and is restricted from its domains a client for another target
    /** The clients of a connection are created from its members (its URLs, the parsed URL and its options), which
        restricted code that was lent the connection can change: a connection whose clients are not bound to its
        creator's target by a rule of their own (see hasCreatorBoundClients()) is used by code restricted from a
        functional domain that its clients use (see getConnectionDomainsImpl()) only with the members that the code
        that created the connection set; a connection whose members were changed since is refused before any client
        is created, whatever members were changed (qore#7327).  Other code is not checked.

        A connection class creates its clients with the object that getLentTargetSource() returns, which calls this
        method; a method that does not create a client itself but changes the state of the connection (ping(), for
        example) calls it first to refuse such code before the state changes.

        @throw PERMISSION-DENIED the calling code is restricted from a domain of the connection's clients, and the
        members that the clients are created from are not the ones that the connection's creator set

        @since %ConnectionProvider 3.1
    */
    final private checkLentTarget() {
        if (!SandboxManager::isLentToRestricted(getConnectionDomainsImpl() | DOM_FILESYSTEM)) {
            return;
        }
        if (isLentTargetConfined()) {
            checkLentTargetIntern();
        } else if (isLentFilePathConfined()) {
            checkLentFilePaths(FilePathOptions);
        }
    }

    #! Refuses a lent connection whose file path options were changed, or options for its clients that name files
    private:internal checkLentFilePaths(list<string> fpo, *hash<auto> options, *string what) {
        *hash<auto> creator = creator_target.opts{fpo};
        foreach string m in (getLentOptionMembers()) {
            if (!creator_target || (self{m}{fpo} ?? {}) !== (creator ?? {})) {
                throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s "
                    "functional domain and may use a connection that unrestricted code created and lent to it only "
                    "with the files and locations that its creator gave it", name, getLentFileDomainNames());
            }
        }
        if (options && (*hash<auto> named = options{fpo})) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s functional "
                "domain and may not give a connection that unrestricted code created and lent to it the %s %y, which "
                "name files or locations", name, getLentFileDomainNames(), what, keys named);
        }
    }

    #! Returns the names of the members that hold the options of the connection's clients
    private:internal list<string> getLentOptionMembers() {
        list<string> rv = ("opts",);
        foreach string m in (getLentOptionMembersImpl()) {
            if (self{m}.typeCode() == NT_HASH) {
                push rv, m;
            }
        }
        return rv;
    }

    #! Returns the names of the domains that file and location options are confined for that the caller lacks
    private:internal string getLentFileDomainNames() {
        int dom = 0;
        foreach int d in ((DOM_FILESYSTEM, DOM_NETWORK)) {
            if (SandboxManager::isLentToRestricted(d)) {
                dom |= d;
            }
        }
        return getDomainNames(dom);
    }

    #! Refuses a lent connection whose members were changed (qore#7327)
    private:internal checkLentTargetIntern() {
        if (creator_target !== getLentTarget()) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s functional "
                "domain and may use a connection that unrestricted code created and lent to it only with the target "
                "that its creator gave it", name, getLentRestrictedDomainNames());
        }
    }

    #! Refuses options that the calling code gives a client or a data provider of a lent connection (qore#7327)
    private:internal checkLentOptions(*hash<auto> options, string what) {
        if (options && (*hash<auto> other = options - LentRuntimeOptions)) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s functional "
                "domain and may not give a connection that unrestricted code created and lent to it the %s %y, which "
                "can change its target", name, getLentRestrictedDomainNames(), what, keys other);
        }
    }

    #! Returns the names of the domains of the connection's clients that the calling code is restricted from
    private:internal string getLentRestrictedDomainNames() {
        int dom = 0;
        int lent = getLentDomains();
        foreach int d in ((DOM_NETWORK, DOM_FILESYSTEM, DOM_DATABASE)) {
            if ((lent & d) && SandboxManager::isLentToRestricted(d)) {
                dom |= d;
            }
        }
        return getDomainNames(dom);
    }

    #! Takes the snapshot of the members that the connection's clients are created from (qore#7327)
    /** The base class takes it when the connection is created and when it is deserialized; a connection class whose
        constructor changes these members after the base class's constructor (\c url, \c safe_url, \c real_url,
        \c urlh, \c orig_opts or \c opts; for example to normalize its options) calls this method once it has set
        them, as restricted code that is lent the connection may use it only with the members of its snapshot (see
        getLentTargetSource())

        The snapshot is the record of the members that the connection's creator chose, also of the classes that its
        options name (see isCreatorClassOption()), so a connection class calls this method only in its constructor:
        called later, it records whatever the members hold then, which code that the connection was lent to may have
        changed.  Code that is restricted from a functional domain of the connection's clients that the creator was not
        restricted from, or that may not load classes while the creator may, cannot take it (\c PERMISSION-DENIED),
        also with a subclass of its own; the snapshot is then unchanged (qore#5742)

        @throw PERMISSION-DENIED the calling code is restricted from a domain (\c NETWORK, \c FILESYSTEM or
        \c DATABASE) that the connection's creator was not restricted from, or may not load classes while the
        connection's creator may (see isCreatorClassOption())

        @since %ConnectionProvider 3.1
    */
    final private takeLentTargetSnapshot() {
        # decided before anything is changed, so that no other thread sees a snapshot of the calling code with the
        # creator's trust (qore#5742)
        # inside a method of a lent object, the code that the object was lent to counts (the domains are lent there)
        int dom = AbstractConnection::getCreatorLentRestrictions() & ~creator_lent_restrictions;
        if (dom) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s functional "
                "domain, which the connection's creator was not restricted from, and cannot take the snapshot of the "
                "connection's members", name, AbstractConnection::getDomainNames(dom));
        }
        if (creator_may_load_classes && !AbstractConnection::getCreatorMayLoadClasses()) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code may not load classes, while the "
                "connection's creator may, and cannot take the snapshot of the connection's members", name);
        }
        creator_target = getLentTarget();
    }

    #! Returns @ref True "True" if a connection option that names Java or Python classes or code has the value that the connection's creator gave it, and that creator may load classes (qore#5742)
    /** A module whose connection options name classes or code that a foreign runtime loads (Java classes, a
        classpath, a JDBC URL with driver properties, ...) refuses such options to code restricted from the
        \c UNCONTROLLED_API functional domain, unless they are the options of a connection that code that may load
        classes created: such restricted code may use a connection that the host created and lent to it with the
        classes that the host chose, but not choose classes itself.

        It returns @ref True "True" only if all of the following hold:
        - the code that created the connection (that ran its constructor, also of a subclass, or deserialized it) was
          not restricted from the \c UNCONTROLLED_API domain by parse options, and no sandbox that does not trust it
          with uncontrolled APIs governed it
        - \a value exists and is identical (\c ===, without conversion) to the value of the option \a opt in the
          connection's options as its creator set them (see takeLentTargetSnapshot())

        Otherwise, also for a connection that has no record of its creator's options, it returns @ref False "False":
        the module then judges the calling code as for an option that the calling code gave itself.  A copy of the
        connection keeps its creator's record, so a copy whose option was changed returns @ref False "False" for it.
        The method reveals nothing about the creator's options other than whether \a value is the creator's.

        The code that deserializes a connection is its creator, as the code that runs a connection provider's lookup
        is the creator of the connections that it creates: trusted code must not deserialize a connection from data
        that restricted code could have produced or changed, nor create connections from options that such code
        chose, if that code may then use them (see @ref sandbox_lent_connections).

        A module checks the value that it then gives the foreign runtime, from a local copy of the options, so that
        a concurrent change of the connection's public members cannot change what is used after the check.

        @param opt the name of the connection option
        @param value the value of the option that the module is about to use

        @return @ref True "True" if \a value is the value that a creator that may load classes gave the option
        \a opt; @ref False "False" if not

        @see isCreatorClassUrl()

        @since %ConnectionProvider 3.1
    */
    final private bool isCreatorClassOption(string opt, auto value) {
        return creator_may_load_classes && exists creator_target && exists value
            && value === creator_target.opts{opt};
    }

    #! Returns @ref True "True" if a URL of the connection that can name Java classes or code is the URL that the connection's creator gave it, and that creator may load classes (qore#5742)
    /** As isCreatorClassOption(), for the connection's URL: a JDBC URL with driver properties, for example, can name
        classes for the driver to load.  It returns @ref True "True" only if the code that created the connection
        may load classes (see isCreatorClassOption()), and \a url is identical (\c ===) to the connection's real URL
        (\c real_url, or \c url if it has none) as its creator set it.  A module therefore checks the URL that it
        gives the foreign runtime as the connection's <tt>real_url ?? url</tt>, taken from a local copy.

        @param url the URL that the module is about to use

        @return @ref True "True" if \a url is the URL that a creator that may load classes gave the connection;
        @ref False "False" if not

        @since %ConnectionProvider 3.1
    */
    final private bool isCreatorClassUrl(auto url) {
        return creator_may_load_classes && exists creator_target && exists url
            && url === (creator_target.real_url ?? creator_target.url);
    }

    #! Returns the members that the connection's clients are created from (qore#7327)
    private:internal hash<auto> getLentTarget() {
        return self{"url", "safe_url", "real_url", "urlh", "orig_opts", "opts"};
    }

    #! Returns the names of the other public members that hold the options that the connection's clients use
    /** Members of a connection class that hold a copy of its options that its clients are created from (as the
        \c real_opts of an HTTP-based connection): for code restricted from the \c FILESYSTEM or \c NETWORK domain
        that is lent the connection, their file and location options (see FilePathOptions) are checked against and
        reset to the options that the connection's creator gave, as \c opts are.  This implementation returns
        @ref nothing

        @since %ConnectionProvider 3.1
    */
    private *list<string> getLentOptionMembersImpl() {
    }

    #! Sets the members that the connection's clients are created from; only on a private copy (qore#7327)
    private:internal setLentTarget(hash<auto> target) {
        self += target;
    }

    #! Returns the object that a client of the connection is created from for the calling code (qore#7327)
    /** The connection itself, unless the calling code was lent the connection and is restricted from a functional
        domain that the connection's clients use, and the clients are not bound to the creator's target by a rule of
        their own (see hasCreatorBoundClients()): then the connection's members are checked (see checkLentTarget()),
        and the object returned is a private copy of the connection whose members are those that its creator set, so
        that a change of the connection's members that the restricted code makes while the client is created (from
        another thread) cannot reach the client.

        Every method of a connection class that creates a client or does I/O for the calling code creates it with
        the object that this method returns, or for a data provider, with getLentDataProviderSource() (the base
        class's entry points do so themselves); see @ref sandbox_lent_connections.

        For code restricted from the \c FILESYSTEM or \c NETWORK domain that is lent an HTTP-based connection, the
        object returned is a private copy whose file and location options (see FilePathOptions) are those that the
        connection's creator gave (qore#7499).  The methods that create the client (getImpl() and getAsyncImpl())
        then run on the copy: a connection class keeps any state that they record in an object that the copy shares,
        not in a member of its own.

        @param rtopts the runtime options of the client, which may hold only options that do not change its target for
        such restricted code (see LentRuntimeOptions)

        @return the object to create the client from

        @throw PERMISSION-DENIED the calling code is restricted from a domain of the connection's clients, and the
        connection's members are not the ones that its creator set, or the runtime options can change the client's
        target

        @since %ConnectionProvider 3.1
    */
    final private AbstractConnection getLentTargetSource(*hash<auto> rtopts) {
        # the common path is one call: only code restricted from a domain that the connection can use is checked
        if (!SandboxManager::isLentToRestricted(getConnectionDomainsImpl() | DOM_FILESYSTEM)) {
            return self;
        }
        return getLentSource(rtopts, "runtime option(s)");
    }

    #! Returns the object that a data provider of the connection is created from for the calling code (qore#7327)
    /** As getLentTargetSource(), for the data provider: for code that was lent the connection and is restricted from a
        domain of its clients, the data provider's constructor options may hold only options that do not change its
        target (see LentRuntimeOptions), as the data provider creates its client from them

        @param constructor_options the constructor options of the data provider

        @return the object to take the members that the data provider is created from

        @throw PERMISSION-DENIED the calling code is restricted from a domain of the connection's clients, and the
        connection's members are not the ones that its creator set, or the constructor options can change the target

        @since %ConnectionProvider 3.1
    */
    final private AbstractConnection getLentDataProviderSource(*hash<auto> constructor_options) {
        if (!SandboxManager::isLentToRestricted(getConnectionDomainsImpl() | DOM_FILESYSTEM)) {
            return self;
        }
        return getLentSource(constructor_options, "data provider option(s)");
    }

    #! Returns the object that a client or data provider is created from for code restricted from a domain
    private:internal AbstractConnection getLentSource(*hash<auto> options, string what) {
        if (isLentTargetConfined()) {
            checkLentTargetIntern();
            checkLentOptions(options, what);
            return getLentCopy();
        }
        if (isLentFilePathConfined()) {
            checkLentFilePaths(FilePathOptions, options, what);
            return getLentFilePathCopy(FilePathOptions);
        }
        return self;
    }

    #! Copies the connection: a copy that code restricted from the \c NETWORK domain makes has no creator proof
    /** The creator proof (see @ref creator_proof) is the proof of the code that created the connection: a copy that
        code that could not take a proof of its own makes (also of a connection that was lent to it) has none, so the
        clients that the copy creates are that code's own, which are refused when they create their connection
        managers, and the copy does not grant the creator's proof to the clients created while its methods run; a copy
        that unrestricted code makes keeps it, and so do the private copies that the connection makes for restricted
        code that was lent it, from which its clients are created (qore#7302 with qore#7499)

        @since %ConnectionProvider 3.1
    */
    copy() {
        if (creator_proof && SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            remove creator_proof;
        }
    }

    #! Returns a private copy of the connection with the file path options that its creator set
    private:internal AbstractConnection getLentFilePathCopy(list<string> fpo) {
        # test hook (a debug build of the library only; see dbgSetLentTargetHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_lent_target_hook) {
            dbg_lent_target_hook(self);
        }
        AbstractConnection c = copy();
        # the private copy creates the connection's clients: it keeps the creator's proof (see copy())
        c.creator_proof = creator_proof;
        c.setLentFilePathOptions(fpo, creator_target);
        return c;
    }

    #! Sets the file path options of the connection; only on a private copy
    private:internal setLentFilePathOptions(list<string> fpo, hash<auto> target) {
        foreach string m in (getLentOptionMembers()) {
            self{m} = (self{m} - fpo) + target.opts{fpo};
        }
    }

    #! Returns a private copy of the connection with the members that its creator set (qore#7327)
    private:internal AbstractConnection getLentCopy() {
        # test hook (a debug build of the library only): runs where restricted code in another thread could change the
        # connection's members after they were checked (see dbgSetLentTargetHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_lent_target_hook) {
            dbg_lent_target_hook(self);
        }
        AbstractConnection c = copy();
        # the private copy creates the connection's clients: it keeps the creator's proof (see copy())
        c.creator_proof = creator_proof;
        c.setLentTarget(creator_target);
        return c;
    }

    #! The runtime options that restricted code that was lent a connection may give its clients (qore#7327)
    /** Options for the client's logging, threads and timeouts, which do not change the client's target
    */
    const LentRuntimeOptions = ("log", "dbglog", "logger", "yield", "start_thread", "reconnect", "connect_timeout",
        "timeout", "async_io");

    #! The connection options that name files that the module code of a connection reads
    /** Code restricted from the \c FILESYSTEM domain that is lent a connection whose scheme declares any of them uses
        it only with the files that its creator gave (see getLentTargetSource())

        @note A sandbox's file-system and network policy also applies to a connection that is lent to the code that
        it governs, including the paths and locations that the lending host configured it with: a host that wants its
        sandboxed tenants to use such a connection allows those paths in the sandbox (see @ref sandbox_lent_connections)
    */
    const FilePathOptions = ("ssl_cert_path", "ssl_key_path", "ssl_ca_file", "ssl_ca_path", "negotiate_keytab",
        "negotiate_credential_cache", "gcp_sa_json_path",
        # the locations of schemas, which can be files
        "swagger", "openapi3", "asyncapi");

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that getLentTargetSource() calls after it checked a lent connection; a debug build only
    /** For tests: the hook is process-wide, so only trusted code with process control can set it, and the method
        exists only in a debug build of the library

        @param hook the hook, called with the connection before its private copy is made, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
    */
    static dbgSetLentTargetHook(*code<nothing(AbstractConnection)> hook) [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted from process control
        SandboxManager::checkProcessWideRegistrationOf("set the lent-target hook of connections", hook);
        dbg_lent_target_hook = hook;
    }
    #! @endcond
%endif

    #! Refuses code restricted from the NETWORK domain a network connection that the connection's creator proof does not allow
    /** A connection class calls this method before it connects a client that it created outside @ref get() and
        @ref getAsync() for the calling code (a synchronous client of a ping, for example), giving the target that the
        client connects to.  Code that is not restricted from the \c NETWORK domain is not checked.  Restricted code
        that was lent the connection may connect only to the connection's own target, as with the clients that
        @ref get() and @ref getAsync() create for it (qore#7262): the origin of \a url (TLS or not, host, port) and the
        proxy must be the ones that the proof that the connection took from the code that created it is bound to; a
        connection without a proof, or another target, is refused before any connection is attempted.  A URL whose
        IPv6 host is not in brackets is ambiguous and refused as well.  A UNIX domain socket target is compared by its
        socket path.

        @param url the URL that the client connects to (an \c http or \c https URL)
        @param proxy_url the URL of the client's proxy, if any

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK domain, and the connection's creator
        proof does not allow the target or the proxy

        @since %ConnectionProvider 3.1
    */
    final private checkLentNetworkTarget(string url, *string proxy_url) {
        if (!SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            return;
        }
        checkBorrowerTarget(url, proxy_url);
    }

    #! Raises an exception if the target or the proxy is not the one that the connection's creator gave (qore#7862)
    /** For the code that checks the target that a client is created for for a restricted borrower of the connection
        (see isRestrictedBorrower() and checkLentAsyncTarget()); checkLentNetworkTarget() does it for code restricted
        from the \c NETWORK domain

        @param url the URL that the client connects to (an \c http or \c https URL)
        @param proxy_url the URL of the client's proxy, if any

        @throw PERMISSION-DENIED the connection's creator proof does not allow the target or the proxy

        @since %ConnectionProvider 3.1
    */
    final private checkBorrowerTarget(string url, *string proxy_url) {
        # the origin (TLS or not, canonical host, port; the schemes that are mapped to HTTP, such as ws and rest, as
        # their clients map them) and the proxy are derived as for the proof itself; an invalid URL allows nothing
        if (!creator_proof || !creator_proof.allowsUrl(url, proxy_url)) {
            throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the NETWORK "
                "functional domain and may connect only to the target of a connection that unrestricted code created "
                "and lent to it", name);
        }
    }

    #! Returns the target of a configured URL (its scheme, host and port), without its user information and path
    /** For a check with checkLentNetworkTarget() of a URL or proxy URL that the connection's client parses as it is (a
        configured URL, which can hold credentials): the target is rebuilt from what parse_url() gives, which is what
        the client connects to: an IPv6 address in brackets, and a UNIX domain socket path as \c "socket=" followed by
        the path with every reserved character encoded

        @param url the configured URL

        @return the URL of its target

        @throw PERMISSION-DENIED the URL cannot be parsed or has no host, so its target cannot be checked

        @since %ConnectionProvider 3.1
    */
    final private string getLentTargetUrl(string url) {
        try {
            hash<UrlInfo> u = parse_url(url);
            # a host (not a socket path) with "?", "#", "/" or white space is not rebuilt: a client can read the host of
            # such a URL otherwise than parse_url() reads the URL (qore#7236)
            if (u.host.val() && (u.host =~ /^\// || u.host !~ /[?#\/\s]/)) {
                string rv = (u.protocol ?? "http") + "://";
                if (u.host =~ /^\//) {
                    if (!u.port) {
                        return rv + "socket=" + encode_url(u.host, True);
                    }
                } else {
                    rv += u.host =~ /:/ ? "[" + u.host + "]" : u.host;
                    if (u.port) {
                        rv += ":" + u.port;
                    }
                    return rv;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # refused below
        }
        throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the NETWORK functional "
            "domain, and the target of a URL of the connection cannot be checked", name);
    }

    #! Marks the connection up after a connection was made successfully with get(), unless a failed ping marked it down
    /** Sets @ref up to @ref True "True" and @ref status to \c "OK", as a successful ping does, but without calling
        @ref handlePingSuccess(), which handles pings only.  A connection that the last ping found down is left down:
        the transition to up is the business of the pings, which a monitor handles (only a ping changes the status of
        a connection that was checked by a ping, as for issue #4852)

        @since %ConnectionProvider 3.1
    */
    private:internal handleConnected() {
        AutoLock al(state_lock);
        if (!down_by_ping) {
            up = True;
            status = "OK";
        }
    }

    #! Sets the state of the connection atomically
    /** @param up the new value of @ref up
        @param status the new value of @ref status
        @param down_by_ping if the state is set by a failed ping

        @since %ConnectionProvider 3.1
    */
    private:internal setState(bool up, string status, bool down_by_ping) {
        AutoLock al(state_lock);
        self.up = up;
        self.status = status;
        self.down_by_ping = down_by_ping;
    }

    #! Sets the status of the connection after an error, without changing @ref up
    private:internal setErrorStatus(hash<ExceptionInfo> ex) {
        AutoLock al(state_lock);
        status = sprintf("%s: %s", ex.err, ex.desc);
    }

    #! Starts customization for the object
    /** @throw CUSTOMIZATION-UNSUPPORTED this exception is thrown if the connection does not support customization
    */
    private startCustomizationImpl() {
        throw "CUSTOMIZATION-UNSUPPORTED", "This connection does not support customization";
    }

    #! returns a data provider object for the connection and subtype passed as an argument
    /** @param subtype the subtype of data provider supported, in case the connection can return multiple data providers
        @param constructor_options any additional constructor options required by the data provider

        @return a data provider object for the connection and subtype passed as an argument

        @throw DATA-PROVIDER-ERROR this object does not support the data provider API or the given subtype is not valid

        This base class method throws a \c DATA-PROVIDER-ERROR exception by default; to support the data provider
        API, override this method in child classes

        @see
        - hasDataProvider()
        - getDataProviderSubtypes()

        @since ConnectionProvider 2.0
    */
    private AbstractDataProvider getDataProviderImpl(string subtype, *hash<auto> constructor_options) {
        throw "DATA-PROVIDER-ERROR", hasDataProvider()
            ? sprintf("%y connections do not support data provider subtypes", getType())
            : sprintf("%y connections do not support the data provider API", getType());
    }

    #! Returns a hash of data provider constructor option info, if applicable
    /** @return a hash of data provider constructor option info for the primary data provider, if applicable

        @since ConnectionProvider 2.0
    */
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        # the base class method returns NOTHING by default
    }

    #! Returns a hash of supported data provider subtypes
    /** @return a hash of supported data provider subtypes

        @since ConnectionProvider 2.0
    */
    private *hash<string, *hash<string, hash<DataProviderOptionInfo>>> getDataProviderSubtypesImpl() {
        # no subtypes supported by default in the base class
    }

    #! Returns options for each data provider subtype
    /**
        @param subtype_options subtype option descriptions
        @param constructor_options any additional constructor options required by the data provider
    */
    private *hash<auto> getSubtypeOptions(*hash<string, hash<DataProviderOptionInfo>> subtype_options,
            *hash<auto> constructor_options) {
        *hash<auto> opts = getRealOptions();
        return map {$1.key: $1.value},
            (map {$1: constructor_options{$1} ?? opts{$1}}, keys subtype_options).pairIterator(),
            exists $1.value;
    }

    #! performs the internal ping
    /** By default this creates a new connection only; override in child classes to implement additional ping logic
    */
    private pingImpl() {
        get();
    }

    #! Parse the URL to a hash
    /** @param url a string with url
        @return hash untyped, depends on the parsing method

        The base implementation calls @ref Qore::parse_url().

        Reimplement \c parseUrl() if your connection uses different URL scheme.
        Like eg. Qore::Datasource connection string.
    */
    # returns hash<auto>: a connection with another URL scheme returns its own hash (DatasourceConnection returns the
    # hash of parse_datasource()), which is stored in urlh (issue #5838)
    private hash<auto> parseUrl(string url) {
        return Qore::parse_url(url);
    }

    #! creates a "safe" URL string with password information removed
    /** @param urlh a parsed hash (as returned from parseUrl()
        @return string with safe URL

        This base/default implementation expects the \c urlh
        as returned by @ref Qore::parse_url())

        The public attribute \c safe_url is created from the \c url calling
        AbstractConnection::getSafeUrl(). Reimplement this method if your
        connection does not follow the standard URL format like:
        @code
scheme://user:pass@hostname:port/path
        @endcode
    */
    private string getSafeUrl(hash<auto> urlh) {
        string url = urlh.protocol + "://";
        bool has_user_or_pass;
        if (urlh.username) {
            url += urlh.username;
            has_user_or_pass = True;
        }
        if (urlh.password) {
            url += ":<masked>";
            if (!has_user_or_pass) {
                has_user_or_pass = True;
            }
        }
        if (has_user_or_pass) {
            url += "@";
        }
        url += urlh.host;
        if (urlh.port)
            url += ":" + urlh.port;
        if (urlh.path && urlh.path != "/")
            url += urlh.path;
        return url;
    }

    #! performs options validation in the constructor
    /** @param options a hash with options from the constructor
        @param check_required check that all required options are set

        @return validated option hash

        This method can be overloaded in connections where are options created dynamically for example

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    private hash<auto> validateOptions(hash<auto> options, bool check_required = True) {
        return ConnectionSchemeCache::validateConnectionOptions(name, getConnectionSchemeInfo(), options,
            check_required);
    }

    #! Common construtor implementation
    /** @param config with the following keys:
        - name (required string): the connection name
        - display_name (optional string): the display name
        - short_desc (optional string): a short description in plain text
        - desc (optional string): a long description with markdown formatting
        - url (required string): the connection URL
        - opts (optional hash): connection options
        - logger (optional LoggerInterface object): logger for the connection
        @param attr optional connection attributes
        - monitor (optional bool): should the connection be monitored?
        - enabled (optional bool): is the connection enabled?
        - locked (optional bool): is the connection locked?
        - debug_data (optional bool): debug data?
        - tags (optional hash): tags for the connection

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
        @throw CONNECTION-URL-ERROR URL is invalid, because it contains control characters
    */
    private:internal constructorInit(hash<auto> config, *hash<auto> attr) {
        # code restricted from the domains of the connection cannot create it (qore#7052)
        checkCreation(config.name);
        # string name, string description, string url, hash<auto> attributes, hash<auto> options) {
        # metadata
        name = getString(config, "name", True);
        display_name = getString(config, "display_name") ?? AbstractDataField::getDisplayName(name);
        desc = getString(config, "desc") ?? AbstractDataProviderType::DefaultDesc;
        short_desc = getString(config, "short_desc") ?? AbstractDataField::getShortDescription(desc);

        # url handling
        url = getString(config, "url", True);
        # remove trailing newlines from the URL
        url =~ s/[\n\r]+$//;
        # check for control characters
        if (url =~ /[\x00-\x1f]/) {
            throw "CONNECTION-URL-ERROR", sprintf("Connection url %y is invalid, because it contains control "
                "characters", get_masked_url(url));
        }
        urlh = parseUrl(self.url);
        safe_url = getSafeUrl(self.urlh);

        # attributes
        monitor = getBool(attr, "monitor") ?? True;
        enabled = getBool(attr, "enabled") ?? True;
        locked = getBool(attr, "locked") ?? False;
        debug_data = getBool(attr, "debug_data") ?? False;
        tags = getHash(attr, "tags") ?? {};

        # set logger, if any
        if (config.logger) {
            if (config.logger instanceof LoggerInterface) {
                setLogger(config.logger);
            } else {
                throw "CONNECTION-OPTION-ERROR", sprintf("Connection option \"logger\" is type %y; expecting a "
                    "\"LoggerInterface\" object", config.logger.fullType());
            }
        }

        opts = validateOptions(getHash(config, "opts") ?? {});
        orig_opts = opts;

        if (opts.disable_automatic_pings) {
            disable_automatic_pings = True;
        }

        setChildCapabilities();
        setRealUrl(url);
        # the proof of the code that creates the connection, bound to the URL that its clients use (its real URL: the
        # HTTP URL of an HTTP-based connection, whatever its scheme) and its proxy (qore#7262)
        creator_proof = HttpClientIo::HttpClientCreatorProof::tryGet(real_url ?? url, {"proxy": opts.proxy});
        # the target that restricted code that is lent the connection is confined to (qore#7327)
        creator_target = getLentTarget();
    }

    #! Called by the constructor to set the real URL
    /** @param url the new URL

        sets the real HTTP URL for HTTP-based connections
    */
    private setRealUrl(*string url) {
        if (exists url) {
            real_url = url;
        }

    }

    #! Returns a hash of connection-defined features
    /** This method returns no value; override in child classes to return features

        @since ConnectionProvider 1.10
    */
    private *hash<string, bool> getFeaturesImpl() {
    }

    #! Returns a redirect to an existing file location scheme for the given path, if supported
    /** The default implementation returns no value; override in child classes that map onto a scheme already
        supported by the \c FileLocationHandler module

        @param path the path relative to the connection's own base location
        @param write @ref True if the location will be written to, @ref False if it will be read

        @return @ref nothing in the base class

        @since ConnectionProvider 3.1
    */
    private *hash<FileLocationRedirect> getFileLocationRedirectImpl(string path, bool write) {
    }

    #! Returns @ref True if this connection provides a native file location handler
    /** The default implementation returns @ref False

        @return @ref False in the base class

        @since ConnectionProvider 3.1
    */
    private bool supportsFileLocationsImpl() {
        return False;
    }

    #! Returns a native file location handler object for this connection
    /** The default implementation throws an exception; override in child classes that provide a native handler

        @throw FILE-LOCATION-UNSUPPORTED this connection does not provide a native file location handler

        @since ConnectionProvider 3.1
    */
    private object getFileLocationHandlerImpl() {
        throw "FILE-LOCATION-UNSUPPORTED", sprintf("connection %y (type %y) does not provide a native file "
            "location handler", name, getType());
    }

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        # this method intentionally left empty
    }

    #! returns the string type name for the connection object
    abstract string getType();

    #! this method must return the connection object corresponding to the object's configuration
    /** @param connect if @ref True "True" then the connection should be returned connected (and if possible a
        round-trip "ping" of the server should be made)
        @param rtopts if the object acquisition requires any runtime options, then these are passed here

        @return the connection object
    */
    private abstract object getImpl(bool connect = True, *hash<auto> rtopts);

    #! Returns the functional domains that the connection's clients use (qore#6981)
    /** Code restricted from any of them cannot create the connection; the connections to a network host return
        @ref Qore::DOM_NETWORK "DOM_NETWORK", those of the file system @ref Qore::DOM_FILESYSTEM "DOM_FILESYSTEM",
        those of a database @ref Qore::DOM_DATABASE "DOM_DATABASE", and a connection whose clients use no functional
        domain returns 0.

        The default implementation returns all of the domains that a connection's clients can use (\c NETWORK,
        \c FILESYSTEM and \c DATABASE), so code restricted from any of them cannot create a connection of a class
        that does not declare its domains; unrestricted code is not affected.  Every connection class should override
        this method, declared \c final, to return the domains that its clients use.

        @since %ConnectionProvider 3.1
    */
    private int getConnectionDomainsImpl() {
        return DOM_NETWORK | DOM_FILESYSTEM | DOM_DATABASE;
    }

    #! Refuses a connection that code restricted from the connection's domains creates or deserializes (qore#7052)
    /** A connection is a capability of the code that creates it: code restricted from the domains that the
        connection's clients use cannot create one, by any constructor, also of a subclass, nor by deserialization,
        so no client of it can be obtained; a connection that unrestricted code created and lends is not refused
    */
    private:internal checkCreation(auto conn_name) {
        int dom = creator_restrictions & getConnectionDomainsImpl();
        if (dom) {
            throw "PERMISSION-DENIED", sprintf("code restricted from the %s functional domain cannot create connection "
                "%y; use a connection that the host provides", AbstractConnection::getDomainNames(dom), conn_name);
        }
    }

    #! Assigns the members of the class after deserialization (qore#7052)
    /** Deserialization creates a connection too, so it is refused to code restricted from the connection's domains;
        the transient members are assigned here, as no automatic member initialization is performed when this method
        is defined
    */
    private:internal deserializeMembers(hash<auto> members) {
        transient_info = {};
        sandbox_check = new DataProvider::DataProviderSandboxCheck();
        state_lock = new Mutex();
        creator_restrictions = AbstractConnection::getCreatorRestrictions();
        creator_lent_restrictions = AbstractConnection::getCreatorLentRestrictions();
        # the deserializing code is the creator of the connection, also of the classes that its options name
        creator_may_load_classes = AbstractConnection::getCreatorMayLoadClasses();
        creator_proof = HttpClientIo::HttpClientCreatorProof::tryGet(members.real_url ?? members.url,
            {"proxy": members.opts.proxy});
        checkCreation(members.name);
        # the transient and internal members are the deserializing process's own, never the serialized data's
        self += members - TransientMembers;
        # the target of the deserialized connection, which the deserializing code creates (qore#7327)
        creator_target = getLentTarget();
        # issue #7236: a connection that was never checked is not up; a connection serialized before
        # ConnectionProvider 3.1 has up True with the status "not checked"
        if (status == "not checked") {
            up = False;
        }
    }

    #! The members that deserializeMembers() assigns itself
    const TransientMembers = ("transient_info", "sandbox_check", "state_lock", "creator_restrictions",
        "creator_proof", "creator_target", "creator_may_load_classes", "creator_lent_restrictions");

    #! The functional domains that a connection's clients can use (see getConnectionDomainsImpl())
    const ConnectionDomains = (DOM_NETWORK, DOM_FILESYSTEM, DOM_DATABASE);

    #! Returns the names of the given connection domains, for messages
    private:internal static string getDomainNames(int dom) {
        list<string> rv = ();
        if (dom & DOM_NETWORK) {
            push rv, "NETWORK";
        }
        if (dom & DOM_FILESYSTEM) {
            push rv, "FILESYSTEM";
        }
        if (dom & DOM_DATABASE) {
            push rv, "DATABASE";
        }
        return rv.join(" and ");
    }

    #! Returns the functional domains of a connection that the calling code is restricted from (qore#6981)
    private:internal static int getCreatorRestrictions() {
        int rv = 0;
        foreach int dom in (ConnectionDomains) {
            if (SandboxManager::isCallerRestricted(dom)) {
                rv |= dom;
            }
        }
        return rv;
    }

    #! Returns the functional domains of a connection that the calling code is restricted from, also the code that a lent object was lent to (qore#5742)
    private:internal static int getCreatorLentRestrictions() {
        int rv = 0;
        foreach int dom in (ConnectionDomains) {
            if (SandboxManager::isLentToRestricted(dom)) {
                rv |= dom;
            }
        }
        return rv;
    }

    #! Returns @ref True "True" if the calling code may load Java and Python classes and native code (qore#5742)
    /** @ref False "False" if it is restricted from the \c UNCONTROLLED_API functional domain (uncontrolled APIs are
        never lent, so a policy barrier or a lent object lends nothing here), or if a sandbox that does not trust it
        with uncontrolled APIs governs it
    */
    private:internal static bool getCreatorMayLoadClasses() {
        return !SandboxManager::isCallerRestricted(DOM_UNCONTROLLED_API) && !SandboxManager::isRestricted();
    }

    #! returns an async-I/O-capable connection object
    /** The default implementation throws \c CONNECTION-ASYNC-UNSUPPORTED.
        Subclasses that support async I/O (e.g., REST connections) override this
        method to return an async-capable variant of the connection object.

        @param connect if @ref True "True" then the connection should be returned connected
        @param rtopts runtime options for connection acquisition

        @return the async-I/O-capable connection object

        @throw CONNECTION-ASYNC-UNSUPPORTED if the connection type does not support async I/O

        @since ConnectionProvider 2.2

        @see getAsync()
    */
    private object getAsyncImpl(bool connect = True, *hash<auto> rtopts) {
        throw "CONNECTION-ASYNC-UNSUPPORTED",
            sprintf("connection type %y does not support async I/O", getType());
    }
}

#! The default post-processing code of connections (not public: only the module's own code uses it)
/** Set by trusted code with AbstractConnection::setPostProcessing(); AbstractConnection::getPostProcessing() does not
    hand it to sandboxed code (qore#6749)
*/
class ConnectionPostProcessing {
    public {
        #! the code, if any
        static *code callback;
    }
}
} # ConnectionProvider namespace
