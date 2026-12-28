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

namespace Priv {
#! The private copy that AbstractConnection::copyWith() is making on the current thread
/** Keys:
    - \c source: the connection that is copied
    - \c set: the code that sets the members of the copy; removed when AbstractConnection::copy() has taken it
    - \c copy: the unique hash of the copy that it was called with
*/
thread_local *hash<auto> connection_copy;
}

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
    when it creates them itself.  Lending an object that holds a connection (a client or a data provider created from
    it) lends the connection with it in the same way: the code that holds the object can take the connection, its
    client and the credentials that the object holds.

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

            It is set to @ref True "True" by a successful ping (@ref handlePingSuccessIntern(), called by @ref ping()
            and subclass \c pingIntern() overrides, or @ref handlePingSuccess(), called by connection monitoring or
            other code that holds the connection), by a successful connection made with @ref get() with \a connect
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
        /** The same header names are bound to the origin of a request on HTTP redirects; this is
            @ref Qore::HttpCredentialHeaders "HttpCredentialHeaders"

            @since ConnectionProvider 3.1
        */
        const hash<string, bool> SensitiveHeaders = Qore::HttpCredentialHeaders;

        #! Text of the case-insensitive regex matching the names of further sensitive headers
        /** This is @ref Qore::HttpCredentialHeaderPattern "HttpCredentialHeaderPattern"

            @since ConnectionProvider 3.1
        */
        const string SensitiveHeaderPattern = Qore::HttpCredentialHeaderPattern;
    }

    private:internal {
        #! The default post-processing code of the objects that every connection creates (see setPostProcessing())
        /** Process-wide; only this class's own methods reach it: not subclasses, other classes or code outside the
            module (qore#6749, qore#9491)
        */
        static *code default_post_processing;

        #! Shortest sensitive value (in bytes) matched as a substring inside a header value
        const int MinimumRedactedSecretLength = 4;

        #! The most work that the redaction of the header options of one call (see redactHeaderOptions()) may take
        /** Each header name, value and list element that is checked counts one unit and one per byte of its text,
            the text of its hexadecimal digits without their separators (see headerTextShown()) one unit and one per
            byte, and the search of a text for each long form of the sensitive values that fits in it one per byte of
            the text (the search of the shorter forms is one native pass over the text); whatever the budget does not
            cover is redacted without being looked at.

            The work of a call is bounded by this budget, and, once for each state of the sensitive values of the
            connection, by the building of their forms, which @ref MaximumHeaderRedactionFormBytes bounds
        */
        const int MaximumHeaderRedactionWork = 65536;

        #! The most bytes of the forms of the sensitive values of a connection (see collectHeaderRedactionContext())
        /** The forms are built once for each state of the sensitive values of the connection and kept with it; the
            header options of a connection whose secrets have more forms are redacted as a whole.

            The limit bounds the bytes of the forms, not the memory that they take: each form is kept as the key of a
            hash and in the compiled search, so the forms of a connection take up to about twice the limit (about
            2 MiB), which is freed with the connection or when its sensitive values change
        */
        const int MaximumHeaderRedactionFormBytes = 1048576;

        #! The longest form of a sensitive value that is searched for with the compiled search of the forms
        /** Longer forms are searched for one by one, and only in texts at least as long as they are
        */
        const int MaximumRedactionRegexFormLength = 128;

        #! The most bytes of the pattern of the compiled search of the forms
        /** The forms past it are searched for one by one
        */
        const int MaximumRedactionRegexPatternSize = 32768;

        #! The value shown in place of a redacted header value or header option
        const string RedactedValue = "<redacted>";

        #! Connection option names that carry outgoing HTTP headers
        const list<string> HeaderOptionNames = ("headers", "ping_headers");
    }

    private:internal {
        # the text given in place of a masked part of a safe URL or of the URL hash of the information (qore#9317)
        const SafeUrlMask = "<masked>";

        #! @ref True "True" if a reimplementation of getSafeUrl(hash) made the safe URL without the base implementation
        /** Such a connection has its own URL syntax, and the \c url_hash of its information is the hash of its
            parseUrl() without the password (see getInfo()); set when the connection is created and when it is
            deserialized, as the safe URL is made then (qore#9317); transient, as a member that is not public is not
            serialized for sandboxed code
        */
        transient bool own_safe_url;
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
        @throw OPTION-ARG-ERROR a \c monitor, \c enabled, \c locked or \c debug_data attribute that is not a
        \c bool or a string that is a boolean value (see @ref connectionprovider_bool_options)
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
        @throw OPTION-ARG-ERROR a \c monitor, \c enabled, \c locked or \c debug_data attribute that is not a
        \c bool or a string that is a boolean value (see @ref connectionprovider_bool_options)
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

        #! The options in which environment variables were replaced, as they were written
        *hash<string, string> given_opts;

        #! The values with which the clients use these options: \c opts is public, and other code can change it
        *hash<string, string> used_opts;

        #! If the code that created the connection may receive the values of the host
        /** Other code can create a connection of a class of its own, which returns a client that it was lent
        */
        transient bool creator_may_receive = SandboxManager::callerMayReceiveHostSecrets();

        #! The path of the URL as it was written if environment variables were replaced in it
        *string given_path;

        #! The path of the URL with the values of the environment variables
        *string used_path;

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

        #! The program id of the code that created the connection (qore#9213)
        /** Initialized from @ref Qore::SandboxManager::getCallerProgramId() at construction and reset in
            @ref deserializeMembers() in lockstep with \c creator_proof (which is only present for HTTP connections),
            so that a serialized value is never taken over; see callerMayUpdateStoredOptions()
        */
        transient *int creator_program_id = SandboxManager::getCallerProgramId();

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

        #! Serializes the access to redaction_cache
        transient Mutex redaction_cache_lock();

        #! The forms of the sensitive values of the connection for header redaction, with the values they were built
        #! from (see getHeaderRedactionContext())
        transient *hash<auto> redaction_cache;

        #! The unrestricted forms of the sensitive values of the connection for identifying credential-derived header
        #! values (see getCredentialValueContext())
        transient *hash<auto> credential_redaction_cache;

%ifdef QoreDebug
        #! The bytes of the forms built for header redaction (see dbgTakeHeaderRedactionBuildWork())
        static int dbg_redaction_build_work = 0;

        #! The work of the redaction of header values (see dbgTakeHeaderRedactionOps())
        static int dbg_redaction_ops = 0;

        #! The work of the masking of safe URLs (see dbgTakeSafeUrlWork())
        static int dbg_safe_url_work = 0;

        #! The most checks of names by the shared rule for one URL (see dbgTakeSafeUrlNameChecks())
        static int dbg_safe_url_checks = 0;

        #! Serializes the changes of dbg_redaction_ops
        static Mutex dbg_redaction_ops_lock();

        #! When set, the forms of the sensitive values cannot be built (see dbgSetHeaderRedactionContextFault())
        static bool dbg_redaction_context_fault;

        #! The number of builds of the forms that fail with an unexpected error (see
        #! dbgSetHeaderRedactionBuildFault())
        static int dbg_redaction_build_fault = 0;

        #! The number of builds of the forms that were started (see dbgTakeHeaderRedactionBuilds())
        static int dbg_redaction_builds = 0;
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
        @throw OPTION-ARG-ERROR a \c monitor, \c enabled, \c locked or \c debug_data attribute that is not a
        \c bool or a string that is a boolean value (see @ref connectionprovider_bool_options)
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
        is called (see getShownUrl()); the base implementation gives the URL with the values of sensitive parameters
        masked too (see @ref connectionprovider_safe_urls)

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
        is refused it, also when trusted code created the connection: get(), getAsync(), getPollImpl(), ping(),
        getFileLocationHandler() and getFileLocationRedirect() call this method first, and so do the methods of the
        connection classes delivered with %Qore that start a poll operation (ex: \c startPollConnect(),
        \c startPollRequest()), give out another client or a token, or return a data provider (getDataProvider(), before
        a client is created).  The connection's class hierarchy decides, as DataProvider::DataProviderSandboxCheck
        describes, so a subclass defined elsewhere is refused like the class that it inherits.

        A connection subclass calls this method in any other public method that does I/O; its getDataProvider() makes
        the check with get(), getAsync() or getLentDataProviderSource().  Code that serves a sandboxed caller on a
        thread that no sandbox governs (ex: a request of a sandboxed user handled by a server thread) calls it with
        @p sandboxed set to @ref True.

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
        # no client is created here
        return getLentTargetSourceIntern().getFileLocationRedirectImpl(path, write);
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
        AbstractConnection src = getLentTargetSourceIntern();
        # the handler's client is created with getAsync(), which reads the certificates for the client
        return src.getFileLocationHandlerImpl();
    }

    #! Sets or clears the default post-processing code of the objects that every connection creates
    /** The code is called with the connection object and the object created by getImpl() or getAsyncImpl() each time
        get() or getAsync() of any connection returns an object, for every caller.

        @param callback the code to call, or @ref nothing "NOTHING" to clear it; it takes the connection object
        and the object created as arguments

        @throw SANDBOX-REGISTRATION-ERROR the calling code is sandboxed or acts for sandboxed code: the code is
        process-wide and runs for every caller

        @note the public static member \c post_processing that this method replaces was removed: any code could
        write it, also the code of sandboxed tenants, which would then get the objects that every connection creates
        for every caller (qore#9491)

        @since ConnectionProvider 3.1
    */
    static setPostProcessing(*code callback) [dom=PROCESS_CONTROL] {
        # process-wide: it runs for every caller, of other tenants and of trusted code (qore#6749)
        SandboxManager::checkProcessWideRegistrationOf("set the default post-processing code of connections", callback);
        default_post_processing = callback;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the default post-processing code of the objects that every connection creates
    /** @return the code set with setPostProcessing(), or @ref nothing "NOTHING" if none is set or if the calling code
        is sandboxed or acts for sandboxed code, which does not get the host's code (see
        @ref sandbox_process_wide_registries)

        @since ConnectionProvider 3.1
    */
    static *code getPostProcessing() [dom=PROCESS_CONTROL] {
        # the code is process-wide and configured by the host: not handed to sandboxed code (qore#6749)
        if (!SandboxManager::isProcessWideRegistrationAllowed()) {
            return;
        }
        return default_post_processing;
    }

    #! Refuses credentials that the user information of a file location cannot carry (qore#8931)
    /** A redirect gives its credentials in the user information of its location, which the target handler parses
        with @ref Qore::parse_url() "parse_url()"; a \c ":" in the user name, or a \c "@", \c "/", \c "?" or \c "#" in
        the user name or the password, could make it find another user name, password or host than the
        connection's, so such credentials cannot be given in a location

        @param conn_name the connection name; used in error messages
        @param username the user name, if any
        @param password the password, if any

        @throw LOCATION-ERROR the user name or the password has a character that the user information of a location
        cannot carry; the error does not give the value

        @since ConnectionProvider 3.1
    */
    private static checkFileLocationUserInfo(string conn_name, *string username, *string password) {
        if (username =~ /[:@\/?#]/) {
            throw "LOCATION-ERROR", sprintf("connection %y cannot be used in file locations: its user name contains a "
                "character (\":\", \"@\", \"/\", \"?\" or \"#\") that the user information of a location cannot "
                "carry", conn_name);
        }
        if (password =~ /[@\/?#]/) {
            throw "LOCATION-ERROR", sprintf("connection %y cannot be used in file locations: its password contains a "
                "character (\"@\", \"/\", \"?\" or \"#\") that the user information of a location cannot carry",
                conn_name);
        }
    }

    #! Checks the CA file of a connection that takes the \c ssl_ca_file option when it is created (qore#9124)
    /** Called by the constructors of the connections that take the \c ssl_ca_file option of
        @ref ConnectionProvider::HttpConnection "HttpConnection" (HttpConnection, HttpBasedConnection and its
        subclasses, such as the REST connections, and the WebSocket, ServerSentEvent, DataStream, IMAP, POP3, SMTP,
        MLLP, Redis and Memcached connections); \c examples/test/runner/test_ca_file_option_checks.py checks that every qlib
        connection that takes the option calls it.

        The file of the \c ssl_ca_file option must hold certificates in PEM format, as the TLS handshake loads only
        those (\c CERTIFICATE blocks, also with the labels \c X509 \c CERTIFICATE and \c TRUSTED \c CERTIFICATE that
        OpenSSL reads), and no private key, which would be exposed to every reader of a file that is meant to be
        public (the handshake loads only the certificates and CRLs of the file, and never uses a key in it): a file
        that holds a private key (ex: the client key given as the CA file by mistake), no certificate, a malformed
        certificate or a certificate in DER format, which the handshake would not load, is refused when the
        connection is created, rather than failing or being used at its first TLS handshake.

        A private key is found, before the content is parsed, by the one rule of every CA certificate option,
        @ref HttpClientIo::http_client_ca_data_has_private_key() "http_client_ca_data_has_private_key()": a private
        key object that OpenSSL's PEM reader reads from the content, as it reads the file of a TLS connection; a line
        that holds \c "begin", then \c "private", then \c "key", in any case, wherever it is in the line (also an
        indented key, a key in a comment or after other text, and a BEGIN line without its END line or with an END
        line of another label); PEM text that holds the bytes of binary data (ex: a key in DER format after the
        certificates); a \c "-----BEGIN " that does not start a complete block (with the END line of its label) of
        the labels of a file of CA certificates (\c CERTIFICATE, \c X509 \c CERTIFICATE, \c TRUSTED
        \c CERTIFICATE, \c X509 \c CRL, \c PUBLIC \c KEY and the \c PARAMETERS labels), or a block whose data is
        not one DER structure that holds no key at any level, also not an encrypted one (a certificate block holds
        only its certificate, a \c TRUSTED \c CERTIFICATE block trust settings too small to hold a key after it);
        or a certificate in DER format followed by more bytes.  The check finds a key that is in the file by mistake
        in PEM or DER format, encrypted or not, also wrapped in another DER structure; text outside the PEM blocks is
        examined only for the BEGIN header of a key (a key in another format, such as a PuTTY key, is not found), and
        data that a writer of the file hides on purpose in pieces in the fields of a structure (ex: the extensions of
        a certificate) cannot be found.  An \c ssl_ca_file location with a
        scheme and the \c ssl_ca_cert_data option are checked with the same rule, so that the same content gives the
        same result in every form.

        The file is checked when the connection is created, also from its configuration; it is not checked again
        when the connection is restored from its serialized form or its client is created, so a file that is
        replaced after the connection is created is not checked.

        The file is read only when the option is set, and only as the TLS client files of a REST connection are:
        for a path (a value without a scheme), and not for code that is restricted or that the connection is lent to,
        whose reads are left to the TLS handshake; the path is read as given, as the TLS handshake opens it (the
        environment variables of the option are substituted when the options are validated).  A location with a
        scheme (ex: \c file:// or \c https://) is not read here: it is read with the \c FileLocationHandler module
        when the connection's client is created, and its content is checked then in the same way, with the same
        errors (see @ref HttpClientIo::http_client_ca_trust_store() "http_client_ca_trust_store()").  The file is
        opened once without waiting for a writer,
        its type is checked on the opened file, and it is read only until more than 8 MiB of it are read (in blocks of
        64 KiB), also when its size is not known (ex: a file of procfs, whose size is 0); a file of /proc or /sys is
        not refused by its path, but by its content or its size, as any other file.  A file that cannot be opened or
        read (ex: a missing file, or one that a file-system policy of a sandbox denies) or that is not a regular file
        (ex: a FIFO or a device) is not checked, and fails at the handshake, as before; a file larger than 8 MiB is
        refused.

        @param location the value of the \c ssl_ca_file option

        @throw CONNECTION-OPTION-ERROR the file holds a private key (by the rule above, which is checked first), no
        certificate, a malformed certificate or a certificate in DER format, or is larger than 8 MiB; the exception
        names the option, but neither the path nor the content of the file

        @since ConnectionProvider 3.10
    */
    private static checkCaFileOption(*string location) {
        if (!location.val() || SandboxManager::isLentToRestricted(DOM_FILESYSTEM) || SandboxManager::isRestricted()) {
            return;
        }
        # a location with a scheme is read and checked when the client is created (qore#8969); the same test as
        # HttpClientIo's, which gives a client a path to read itself and reads a location into a trust store
        if (location =~ /^[A-Za-z][A-Za-z0-9+.\-]*:\/\//) {
            return;
        }
        string path = location;
        int max = 8 * 1024 * 1024;
        *binary content;
        try {
            # a FIFO or a device is not opened: its open can block or have an effect
            *hash<StatInfo> st = hstat(path);
            if (!st || st.type != "REGULAR") {
                return;
            }
            # the file is opened without waiting for a writer, and its type is checked on the opened file, so that a
            # file that is replaced after the check above is not read; its size is not trusted (a file of procfs has
            # the size 0), so it is read in blocks until its end or until more than the limit is read (a block of
            # 64 KiB, a multiple of the record size of procfs files such as /proc/self/pagemap, which refuse a read
            # of another size)
            File f();
            f.open2(path, O_RDONLY | O_NONBLOCK);
            if (f.hstat().type != "REGULAR") {
                return;
            }
            content = binary();
            while (content.size() <= max) {
                *binary block = f.readBinary(64 * 1024);
                if (!block) {
                    break;
                }
                content += block;
            }
        } catch (hash<ExceptionInfo> ex) {
            # a file that cannot be opened or read (also one that a file-system policy denies) fails at the TLS
            # handshake, as before
            return;
        }
        if (content.size() > max) {
            throw "CONNECTION-OPTION-ERROR", "option \"ssl_ca_file\" names a file that is larger than 8 MiB; it must "
                "hold only the CA certificates that the server is verified against";
        }
        # the content is never shown: a file given by mistake can hold a secret
        string pem = content ? content.toString("ISO-8859-1") : "";
        # the one rule of every CA certificate option, before the content is parsed (qore#9124)
        if (HttpClientIo::http_client_ca_data_has_private_key(content)) {
            throw "CONNECTION-OPTION-ERROR", "option \"ssl_ca_file\" names a file that holds a private key, or a PEM "
                "block that a file of CA certificates does not hold; it must hold only the CA certificates that the "
                "server is verified against";
        }
        # the PEM certificate blocks that OpenSSL loads as trust: every one must be complete and hold a valid
        # certificate (for a TRUSTED CERTIFICATE, the certificate at the start of its content, which its trust
        # settings follow)
        int begins = elements (pem =~ x/(-----BEGIN (?:X509 |TRUSTED )?CERTIFICATE-----)/g);
        *list<string> blocks = (pem =~ x/-----BEGIN ((?:X509 |TRUSTED )?CERTIFICATE)-----([^-]*)-----END \1-----/gs);
        bool cert = begins && elements blocks == 2 * begins;
        for (int i = 1; cert && i < elements blocks; i += 2) {
            try {
                new SSLCertificate(parse_base64_string(blocks[i]));
            } catch () {
                cert = False;
            }
        }
        if (cert) {
            return;
        }
        if (!begins && content) {
            # a certificate in DER format, which the TLS handshake does not load
            bool der;
            try {
                new SSLCertificate(content);
                der = True;
            } catch () {
            }
            if (der) {
                throw "CONNECTION-OPTION-ERROR", "option \"ssl_ca_file\" names a file that holds a certificate in DER "
                    "format; it must hold the CA certificates in PEM format";
            }
        }
        throw "CONNECTION-OPTION-ERROR", "option \"ssl_ca_file\" names a file that does not hold certificates in PEM "
            "format";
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

        A successful ping marks the connection up (@ref handlePingSuccessIntern()), and a failed ping marks it down
        (@ref handlePingFailedIntern()), also when @ref PF_THROW_EXCEPTION is set and the error is thrown; see @ref up.

        An automatic ping (@ref PF_AUTOMATIC_PING) of a connection whose automatic pings are disabled (the
        \c disable_automatic_pings option) checks nothing: it leaves @ref up, @ref status and @ref last_check as they
        are and returns \c ok @ref True "True" with \c ping_info <tt>{"skipped": True}</tt>

        @throw PERMISSION-DENIED the connection is an @ref FtpConnection, an @ref HttpConnection or a
        @ref FilesystemConnection, and the calling code is restricted from the functional domain of its clients and
        was not lent the connection (see checkCallerClientDomains(); qore#6954); raised before the ping, whatever
        \a ping_flags, and the state of the connection is not changed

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
        # the client of the ping is created by the module's code only for code that may use its domain (qore#6954);
        # refused before the status of the connection changes
        checkCallerClientDomains(getModuleClientDomains());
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
            *hash<ExceptionInfo> path_error = getPathError(ex);
            if (path_error) {
                ex = path_error;
            }
            # issue #7236: a failed ping marks the connection down, also when the error is thrown; a connection made
            # by the ping before it failed has marked it up
            handlePingFailedIntern(delta, ex);
            if (ping_flags & PF_THROW_EXCEPTION) {
                if (path_error) {
                    throw ex.err, ex.desc, ex.arg;
                }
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
        handlePingSuccessIntern(delta);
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

        Without \c with_passwords, the options that the connection scheme declares sensitive are left out of the
        \c opts of the result, the credentials in its header options are redacted, and the URLs that the option
        values hold are given with their passwords masked (\c "http://user:<masked>@host"), as the URL of the
        connection is (qore#9299)

        Without \c with_passwords, the \c url (the safe URL; see getSafeUrl()) and the \c url_hash are rebuilt from the
        parsed URL by the rules of @ref connectionprovider_safe_urls "Safe Connection URLs": the \c url_hash has no
        password, and the values of the sensitive query and \c ";" parameters in its \c path, \c username and
        \c host are masked (qore#9317); a connection whose reimplementation of getSafeUrl(hash) makes its safe URL
        without calling the base implementation has a URL syntax of its own, and its \c url_hash is the hash that its
        parseUrl() returns, without the \c password key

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
            if (own_safe_url) {
                # a connection with its own URL syntax gives the hash of its parseUrl() without the password, as its
                # safe URL is its own too (qore#9317)
                delete h.url_hash.password;
            } else {
                # the URL hash has the masked parts of the safe URL (qore#9317)
                h.url_hash = getSafeUrlHash(urlh);
            }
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
        # the definition of credential headers is shared with the HTTP redirect handling of HTTPClient
        return HTTPClient::isCredentialHeader(name) || (extra && extra{name.lwr()});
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

%ifdef QoreDebug
    #! Adds to the count of the work of header redaction (see dbgTakeHeaderRedactionOps())
    private:internal static addRedactionOps(int ops) {
        AutoLock al(dbg_redaction_ops_lock);
        dbg_redaction_ops += ops;
    }

    #! @cond nodoc
    #! Returns the work that the redaction of header values took since the last call, and resets the count
    /** A debug build only.  For tests: the count is process-wide; it counts the units of
        @ref MaximumHeaderRedactionWork that the checks took and the steps of the searches of their texts, so only
        trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static int dbgTakeHeaderRedactionOps() [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted with PO_NO_PROCESS_CONTROL; restricted Programs
        # load this module, so it does not call Program::getCallerCapabilityMask(), which is of that domain itself
        SandboxManager::checkProcessWideRegistration("read and reset the header redaction operation count of "
            "connections");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read and reset the header redaction operation count of connections "
                "from a context with restricted process control";
        }
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_redaction_ops;
        dbg_redaction_ops = 0;
        return rv;
    }

    #! Makes the building of the forms of the sensitive values for header redaction fail, or succeed again
    /** A debug build only.  For tests: the fault is process-wide; the header options are then redacted as a whole
        (see redactHeaderOptions()), so only trusted code with process control can set it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetHeaderRedactionContextFault(bool fault) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("set the header redaction context fault of connections");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the header redaction context fault of connections from a context "
                "with restricted process control";
        }
        AutoLock al(dbg_redaction_ops_lock);
        dbg_redaction_context_fault = fault;
    }

    #! Returns the bytes of the forms built for header redaction since the last call, and resets the count
    /** A debug build only.  For tests: the count is process-wide; the forms of a connection are built only when its
        sensitive values change (see getHeaderRedactionContext()), so only trusted code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static int dbgTakeHeaderRedactionBuildWork() [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("read and reset the header redaction build work count of "
            "connections");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read and reset the header redaction build work count of connections "
                "from a context with restricted process control";
        }
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_redaction_build_work;
        dbg_redaction_build_work = 0;
        return rv;
    }

    #! Makes the next builds of the forms of the sensitive values fail with an unexpected error
    /** A debug build only.  For tests: the fault is process-wide; an unexpected error is not kept with the connection,
        unlike the limit of the forms and a sensitive value of a type that has none (see getHeaderRedactionContext()),
        so only trusted code with process control can set it

        @param count the number of builds that fail

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetHeaderRedactionBuildFault(int count) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("set the header redaction build fault of connections");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the header redaction build fault of connections from a context "
                "with restricted process control";
        }
        AutoLock al(dbg_redaction_ops_lock);
        dbg_redaction_build_fault = count;
    }

    #! Returns the number of builds of the forms of the sensitive values started since the last call, and resets it
    /** A debug build only.  For tests: the count is process-wide; it includes the builds that fail, so only trusted
        code with process control can call it

        @throw SANDBOX-REGISTRATION-ERROR the caller is sandboxed or acts for sandboxed code
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static int dbgTakeHeaderRedactionBuilds() [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistration("read and reset the header redaction build count of connections");
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot read and reset the header redaction build count of connections from a "
                "context with restricted process control";
        }
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_redaction_builds;
        dbg_redaction_builds = 0;
        return rv;
    }
    #! @endcond
%endif

    #! Returns the canonical byte forms of a secret
    /** Returns a hash with \c eight: the distinct single-byte-unit forms (the native bytes, the UTF-8 bytes, and the
        ISO-8859-1 bytes where representable), \c le and \c be: the UTF-16LE and UTF-16BE bytes where the secret
        converts, and \c bom_le and \c bom_be: the same after their byte order mark; never throws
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
        return {
            "eight": eight,
            "le": le,
            "be": be,
            # the "UTF-16" output of iconv and Java: the bytes after a byte order mark
            "bom_le": exists le ? <fffe> + le : NOTHING,
            "bom_be": exists be ? <feff> + be : NOTHING,
        };
    }

    #! Returns the canonical byte forms of a secret given as bytes in an unknown encoding (read as ISO-8859-1)
    private:internal static hash<auto> canonicalBytesForms(binary b) {
        return AbstractConnection::canonicalForms(binary_to_string(b, "ISO-8859-1"));
    }

    #! Charges work to the budget of a redaction; returns @ref False, and takes the last unit, if it does not fit
    private:internal static bool chargeRedactionWork(reference<int> budget, reference<int> work, int units) {
        if (units > budget) {
            if (budget > 0) {
                --budget;
                ++work;
            }
            return False;
        }
        budget -= units;
        work += units;
        return True;
    }

    #! Returns @ref True if a text is in the safe set of header redaction
    /** The safe set is the printable ASCII text without the characters and sequences that introduce an escape or an
        encoding: \c '%' (percent escapes), backslash (JSON and other escapes), \c '&' and \c '#' (HTML and XML
        character references), \c '+' (UTF-7 and HTML form spaces), and \c '=' followed by two hexadecimal digits or
        \c '?' (quoted-printable and RFC 2047 encoded words); a \c '=' that starts neither, as in \c "charset=utf-8"
        or a base64 padding, and a \c ';', which ends a character reference only after a \c '&', are in the safe set
    */
    private:internal static bool textInSafeSet(string t) {
        return t =~ /^[\x20-\x22\x24\x27-\x2a\x2c-\x5b\x5d-\x7e]*\z/ && t !~ /=([0-9A-Fa-f]{2}|\?)/;
    }

    #! Returns the hexadecimal digits of a text joined without the separators and \c "0x" prefixes of their pairs
    /** Hexadecimal digit pairs with a run of one to three printable ASCII characters that are neither letters nor
        digits between them (as \c '-', \c ':', \c '_', \c '/', \c '|', \c ", ", \c " - " or two spaces), or
        with a \c "0x" or \c "0X" prefix (also with no separator, as in \c "0x4b0x6b"), are the hexadecimal form of
        bytes, which the forms of the sensitive values have without separators and prefixes (see
        collectHeaderRedactionContext())

        @return the text with the prefixes of its pairs and the separators between them removed, or @ref nothing if
        it has neither
    */
    private:internal static *string joinedHexText(string u) {
        if (u !~ /0[xX][0-9a-fA-F]{2}|[0-9a-fA-F]{2}[\x20-\x2f\x3a-\x40\x5b-\x60\x7b-\x7e]{1,3}[0-9a-fA-F]{2}/) {
            return;
        }
        string j = u;
        j =~ s/0[xX](?=[0-9a-fA-F]{2})//g;
        j =~ s/(?<=[0-9a-fA-F]{2})[\x20-\x2f\x3a-\x40\x5b-\x60\x7b-\x7e]{1,3}(?=[0-9a-fA-F]{2})//g;
        return j != u ? j : NOTHING;
    }

    #! Returns @ref True if a text equals or holds a form of a sensitive value, or if the budget does not cover its
    #! search (see headerTextShown())
    private:internal static bool textHoldsForm(string u, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        string lower = u.lwr();
        if (ctx.eq{lower}) {
            return True;
        }
        if (ctx.re) {
            # one native pass over the text, whose cost per byte grows with the number of forms in the search,
            # which MaximumRedactionRegexPatternSize bounds
            work += u.size();
            if (ctx.re.match(u)) {
                return True;
            }
        }
        # the long forms, in the order of their size: only those that fit in the text are searched for
        foreach string f in (ctx.long) {
            if (f.size() > lower.size()) {
                break;
            }
            if (!AbstractConnection::chargeRedactionWork(\budget, \work, lower.size())) {
                return True;
            }
            if (lower.find(f) >= 0) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if a text of a header (a name, or a value or element as text) may be shown
    /** A text is shown only if the budget covers it (one unit and one per byte), and:
        - if the connection has sensitive values: if it is in the safe set (see textInSafeSet()), and if neither it
          nor the text of its hexadecimal digits without their separators (see joinedHexText()) equals or holds a
          form of a sensitive value (see collectHeaderRedactionContext()), compared without regard to case;
        - if the connection has none: if it is printable ASCII without \c '%' and backslash escapes.

        Never throws.
    */
    private:internal static bool headerTextShown(string s, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (!AbstractConnection::chargeRedactionWork(\budget, \work, s.size() + 1)) {
            return False;
        }
        try {
            string u = s.encoding() == "UTF-8" ? s : convert_encoding(s, "UTF-8");
            if (!ctx.secrets) {
                # printable ASCII only, without '%' (0x25) and backslash (0x5c) escapes
                return u =~ /^[\x20-\x24\x26-\x5b\x5d-\x7e]*\z/;
            }
            if (!AbstractConnection::textInSafeSet(u)
                    || AbstractConnection::textHoldsForm(u, ctx, \budget, \work)) {
                return False;
            }
            # the hexadecimal form of a secret with separators or prefixes between its bytes
            *string joined = AbstractConnection::joinedHexText(u);
            if (joined && (!AbstractConnection::chargeRedactionWork(\budget, \work, joined.size() + 1)
                    || AbstractConnection::textHoldsForm(joined, ctx, \budget, \work))) {
                return False;
            }
            return True;
        } catch () {
            # fail closed
        }
        return False;
    }

    #! Returns @ref True if a header value, or an element of a list value, that is not a list may be shown
    /** \c NOTHING and \c NULL are shown; strings, and booleans, integers, floats and dates by their string form, are
        shown if headerTextShown() shows them; values of any other type (binary, number, hash, list, object, closure,
        reference) are redacted without being looked at.  Never throws.
    */
    private:internal static bool headerScalarShown(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return AbstractConnection::chargeRedactionWork(\budget, \work, 1);
            case NT_STRING:
                return AbstractConnection::headerTextShown(v, ctx, \budget, \work);
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_DATE:
                try {
                    return AbstractConnection::headerTextShown(string(v), ctx, \budget, \work);
                } catch () {
                    # fail closed
                }
                return False;
        }
        return False;
    }

    #! Returns @ref True if a header value may be shown: a value that headerScalarShown() shows, or a list of them
    /** A list is not looked into further: a list in a list is redacted with the list.  Never throws.
    */
    private:internal static bool headerValueShown(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (v.typeCode() != NT_LIST) {
            return AbstractConnection::headerScalarShown(v, ctx, \budget, \work);
        }
        if (!AbstractConnection::chargeRedactionWork(\budget, \work, v.size() + 1)) {
            return False;
        }
        # each element pays for itself: the units of the elements were only reserved
        budget += v.size();
        work -= v.size();
        foreach auto elem in (v) {
            if (!AbstractConnection::headerScalarShown(elem, ctx, \budget, \work)) {
                return False;
            }
        }
        return True;
    }

    #! Returns the strict percent form of bytes: every byte except ASCII letters, digits and \c "-._~" as \c %HH
    /** @param b the bytes
        @param lower the case of the hexadecimal digits
        @param js leave \c "!*'()" as they are too, as JavaScript's \c encodeURIComponent() does
    */
    private:internal static string percentForm(binary b, bool lower = False, bool js = False) {
        string fmt = lower ? "%%%02x" : "%%%02X";
        string rv = "";
        for (int i = 0; i < b.size(); ++i) {
            int c = b[i];
            if ((c >= 0x30 && c <= 0x39) || (c >= 0x41 && c <= 0x5a) || (c >= 0x61 && c <= 0x7a) || c == 0x2d
                    || c == 0x2e || c == 0x5f || c == 0x7e
                    || (js && (c == 0x21 || c == 0x2a || c == 0x27 || c == 0x28 || c == 0x29))) {
                rv += chr(c);
            } else {
                rv += sprintf(fmt, c);
            }
        }
        return rv;
    }

    #! Returns the sensitive values of a connection that the forms for header redaction are built from
    /** A date or number is given by its string form, which its forms are built from, so that two values with the
        same forms are the same (see getHeaderRedactionContext()).

        @param sensitive the names of the sensitive options of the connection scheme

        @return a hash with \c secrets: the values of the sensitive options other than \c password, \c passwords:
        the values of the \c password option, \c usernames: the values of the \c username option,
        \c client_ids and \c client_secrets: the values of the \c oauth2_client_id and \c oauth2_client_secret
        options, \c url_username and \c url_password: those of the URL, and \c extra: the values of the
        \c token_api_key_header option; each from the options given, the options of the connection and its
        original options
    */
    private:internal static hash<auto> collectHeaderRedactionSources(list<string> sensitive, *hash<auto> opts,
            *hash<auto> self_opts, *hash<auto> orig_opts, *hash<auto> urlh) {
        list<auto> secrets = ();
        list<auto> passwords = ();
        list<auto> client_secrets = ();
        code value = auto sub (auto v) {
            return (v.typeCode() == NT_DATE || v.typeCode() == NT_NUMBER) ? string(v) : v;
        };
        foreach string k in (sensitive) {
            foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
                if (!exists src{k}) {
                    continue;
                }
                if (k == "password") {
                    push passwords, value(src{k});
                } else {
                    push secrets, value(src{k});
                    if (k == "oauth2_client_secret") {
                        push client_secrets, value(src{k});
                    }
                }
            }
        }
        list<auto> usernames = ();
        list<auto> client_ids = ();
        list<auto> extra = ();
        foreach *hash<auto> src in ((opts, self_opts, orig_opts)) {
            if (exists src.username) {
                push usernames, value(src.username);
            }
            if (exists src.oauth2_client_id) {
                push client_ids, value(src.oauth2_client_id);
            }
            if (exists src.token_api_key_header) {
                push extra, src.token_api_key_header;
            }
            if (exists src.sensitive_headers) {
                extra += src.sensitive_headers;
            }
        }
        return {
            "secrets": secrets,
            "passwords": passwords,
            "usernames": usernames,
            "client_ids": client_ids,
            "client_secrets": client_secrets,
            "url_username": urlh.username,
            "url_password": urlh.password,
            "extra": extra,
        };
    }

    #! Returns the canonical forms of a sensitive value (see canonicalForms()), or @ref nothing for an empty value
    /** A string gives its own forms, binary data the forms of its bytes, and an integer, float, number, boolean or
        date those of its string form; a value of any other type has no forms that can be built: it raises an
        exception, and the header options are then redacted as a whole
    */
    private:internal static *hash<auto> headerRedactionSecretForms(auto v) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return;
            case NT_STRING:
                return v.val() ? canonicalForms(v) : NOTHING;
            case NT_BINARY:
                return v.size() ? canonicalBytesForms(v) : NOTHING;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BOOLEAN:
            case NT_DATE:
                return canonicalForms(string(v));
        }
        throw "HEADER-REDACTION-UNSUPPORTED-VALUE", sprintf("a sensitive value of type %y has no forms", v.type());
    }

    #! Builds the forms of the sensitive values of a connection and the search for them in header texts
    /** The forms of each secret are built from each of its byte forms (see canonicalForms(): the native, UTF-8 and
        ISO-8859-1 bytes, and the UTF-16LE and UTF-16BE bytes with and without a byte order mark): the bytes
        themselves, their standard and URL-safe base64 forms without padding, at each alignment (the base64 of the
        bytes after one and two other bytes, and before others, without the characters that depend on them), with
        padding for a secret too short to be searched for in a text, and their hexadecimal form (which a text is
        also compared with without the separators between its bytes, see joinedHexText()); for each password, the
        same forms of \c "user:password" for each pair of a username form and a password form (as the \c Authorization
        header of Basic authentication holds them), from the option and URL values and from the bytes of their
        percent-decoded URL values, and of \c "client_id:client_secret" for the OAuth2 client credentials, also
        percent-encoded; and the base64 forms of the percent and base64 forms of the native, UTF-8 and ISO-8859-1
        bytes.  A text with a byte outside the safe set (see headerTextShown()) is never shown, so the forms that have
        one are not kept.  A form matches a text that equals it; a form of a secret of at least
        @ref MinimumRedactedSecretLength bytes, and of at least as many bytes itself, matches a text that holds it; both
        without regard to case.

        The forms take at most @ref MaximumHeaderRedactionFormBytes bytes: a connection whose secrets have more
        raises an exception, and its header options are redacted as a whole.

        @param sources the sensitive values (see collectHeaderRedactionSources())

        @return a hash with \c secrets: whether the connection has sensitive values, \c eq: the forms in lower case,
        \c re: the compiled search of the shorter forms that are found in a text, \c long: the longer forms that
        are found in a text, in lower case, in the order of their size, and \c extra_headers: the lower-case names
        of the extra sensitive headers
    */
    private:internal static hash<auto> collectHeaderRedactionContext(hash<auto> sources) {
%ifdef QoreDebug
        {
            AutoLock al(dbg_redaction_ops_lock);
            ++dbg_redaction_builds;
            if (dbg_redaction_build_fault > 0) {
                --dbg_redaction_build_fault;
                throw "HEADER-REDACTION-TEST-BUILD-FAULT", "an unexpected error while the forms are built";
            }
        }
%endif
        hash<string, bool> eq = {};
        hash<string, bool> found = {};
        int form_bytes = 0;
%ifdef QoreDebug
        on_exit {
            AutoLock al(dbg_redaction_ops_lock);
            dbg_redaction_build_work += form_bytes;
        }
%endif
        code charge = sub (int n) {
            form_bytes += n;
            if (form_bytes > MaximumHeaderRedactionFormBytes) {
                throw "HEADER-REDACTION-FORM-LIMIT", sprintf("the forms of the sensitive values take more than %d "
                    "bytes", MaximumHeaderRedactionFormBytes);
            }
        };
        code add_text = sub (string t, bool sub_ok) {
            # only forms in the safe set can be in a text that is shown
            if (!t.size() || !AbstractConnection::textInSafeSet(t)) {
                return;
            }
            string l = t.lwr();
            if (!eq{l}) {
                charge(l.size());
                eq{l} = True;
            }
            if (sub_ok && t.size() >= MinimumRedactedSecretLength) {
                found{l} = True;
            }
        };
        code add_b64 = sub (binary b, bool sub_ok) {
            string padded = make_base64_string(b);
            string unpadded = regex_subst(padded, "=+$", "");
            add_text(unpadded, sub_ok);
            add_text(replace(replace(unpadded, "+", "-"), "/", "_"), sub_ok);
            if (!sub_ok) {
                # a form that is only compared with whole texts: also with its padding, which a text in the safe set
                # can hold
                if (padded != unpadded) {
                    add_text(padded, False);
                    add_text(replace(replace(padded, "+", "-"), "/", "_"), False);
                }
                return;
            }
            # the base64 of the bytes after 0, 1 and 2 other bytes and before others: without the characters that
            # depend on the other bytes (the first 0, 2 or 3 and a last partial one)
            foreach int off in (xrange(3)) {
                binary pb = off ? (off == 1 ? <00> : <0000>) + b : b;
                string enc = regex_subst(make_base64_string(pb), "=+$", "");
                int full = (8 * pb.size()) / 6;
                int start = (0, 2, 3)[off];
                if (full - start >= MinimumRedactedSecretLength) {
                    string t = enc.substr(start, full - start);
                    add_text(t, True);
                    add_text(replace(replace(t, "+", "-"), "/", "_"), True);
                }
            }
        };
        code add_bytes = sub (binary b) {
            if (!b.size()) {
                return;
            }
            bool sub_ok = b.size() >= MinimumRedactedSecretLength;
            charge(b.size());
            add_text(byteString(b), sub_ok);
            add_b64(b, sub_ok);
            # a hexadecimal form with separators between its bytes is compared without them (see joinedHexText())
            add_text(make_hex_string(b), sub_ok);
        };
        code add_canonical = sub (hash<auto> cf) {
            foreach binary b in (cf.eight) {
                add_bytes(b);
                # the base64 forms of the percent and base64 forms of the bytes
                bool sub_ok = b.size() >= MinimumRedactedSecretLength;
                string b64 = make_base64_string(b);
                string unpadded = regex_subst(b64, "=+$", "");
                foreach string t in ((percentForm(b), percentForm(b, True), percentForm(b, False, True), b64, unpadded,
                        replace(replace(unpadded, "+", "-"), "/", "_"))) {
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
            }
            foreach string k in (("le", "be", "bom_le", "bom_be")) {
                if (exists cf{k}) {
                    add_bytes(cf{k});
                }
            }
        };
        # the canonical forms of the distinct values of a list, in their order
        code distinct_forms = list<hash<auto>> sub (list<auto> values) {
            list<hash<auto>> rv = ();
            hash<string, bool> seen = {};
            foreach auto v in (values) {
                *hash<auto> cf = AbstractConnection::headerRedactionSecretForms(v);
                if (!cf) {
                    continue;
                }
                string k = make_base64_string(cf.eight[0]);
                if (!seen{k}) {
                    seen{k} = True;
                    push rv, cf;
                }
            }
            return rv;
        };
        # the forms of the URL value of a username or password: the value and its percent-decoded bytes
        code url_values = list<hash<auto>> sub (auto v) {
            if (v.typeCode() != NT_STRING || !v.val()) {
                return ();
            }
            list<hash<auto>> rv = (canonicalForms(v),);
            # the value that a client sends: decoded once, in its own encoding if it is valid UTF-8 and as bytes
            # otherwise
            try {
                string d = decode_url(v);
                if (d.val()) {
                    push rv, canonicalForms(d);
                }
            } catch () {
                push rv, canonicalBytesForms(percentDecodeOnce(v));
            }
            return rv;
        };

        foreach hash<auto> cf in (distinct_forms(sources.secrets)) {
            add_canonical(cf);
        }
        list<hash<auto>> passwords = distinct_forms(sources.passwords) + url_values(sources.url_password);
        foreach hash<auto> cf in (passwords) {
            add_canonical(cf);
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
        code add_pairs = sub (list<hash<auto>> users, list<hash<auto>> pws, bool pct) {
            foreach hash<auto> u in (users) {
                foreach hash<auto> pw in (pws) {
                    foreach binary ub in (u.eight) {
                        foreach binary pb in (pw.eight) {
                            add_pair(ub + <3a> + pb);
                            if (pct) {
                                # as RFC 6749 section 2.3.1 has them: each percent-encoded
                                add_pair(binary(percentForm(ub) + ":" + percentForm(pb)));
                            }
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
        };
        if (passwords) {
            add_pairs(distinct_forms(sources.usernames) + url_values(sources.url_username), passwords, False);
        }
        if (sources.client_secrets) {
            add_pairs(distinct_forms(sources.client_ids), distinct_forms(sources.client_secrets), True);
        }

        hash<string, bool> extra_headers = {};
        foreach auto h in (sources.extra) {
            if (h.typeCode() == NT_STRING && h.val()) {
                extra_headers{h.lwr()} = True;
            }
        }

        # the compiled search of the shorter forms, and the longer forms in the order of their size
        list<string> forms = sort(keys found, int sub (string a, string b) { return a.size() <=> b.size(); });
        list<string> in_re = ();
        int pattern_size = 0;
        list<string> long = ();
        foreach string f in (forms) {
            if (f.size() <= MaximumRedactionRegexFormLength
                    && pattern_size + f.size() + 5 <= MaximumRedactionRegexPatternSize) {
                # the forms have no backslash, so \Q...\E quotes them
                push in_re, "\\Q" + f + "\\E";
                pattern_size += f.size() + 5;
            } else {
                push long, f;
            }
        }
        return {
            "secrets": eq.size() > 0,
            "eq": eq,
            "re": in_re ? new Regex(in_re.join("|"), RE_Caseless) : NOTHING,
            "long": long,
            "extra_headers": extra_headers,
        };
    }

    #! Returns the forms of the sensitive values of the connection for header redaction
    /** The forms are built when the sensitive values change and kept with the connection (see
        collectHeaderRedactionContext()), with the header options that were last redacted with them; raises an
        exception if they cannot be built, and the header options are then redacted as a whole.  A failure that the
        values cause (the limit of the forms, or a value of a type that has none) is kept with the forms, so that the
        same values are not built again; after any other error, the forms are built again on the next call

        @param sensitive the names of the sensitive options of the connection scheme
        @param opts the options
        @param hdr_in the header options to redact

        @return a hash with \c ctx: the forms (see collectHeaderRedactionContext()), \c sources: the values they were
        built from (see collectHeaderRedactionSources()), and \c out: the header options redacted, if \a hdr_in has
        the same values (with the same types) as the header options last redacted with these forms (see
        storeRedactedHeaderOptions())
    */
    private:internal hash<auto> getHeaderRedactionContext(list<string> sensitive, *hash<auto> opts,
            hash<auto> hdr_in) {
%ifdef QoreDebug
        {
            AutoLock al(dbg_redaction_ops_lock);
            if (dbg_redaction_context_fault) {
                throw "HEADER-REDACTION-TEST-FAULT", "the forms of the sensitive values are not built in this test";
            }
        }
%endif
        hash<auto> sources = AbstractConnection::collectHeaderRedactionSources(sensitive, opts, self.opts, orig_opts,
            urlh);
        {
            AutoLock al(redaction_cache_lock);
            # the same values (with the same types) have the same forms
            if (redaction_cache && redaction_cache.sources === sources) {
                if (redaction_cache.failed) {
                    throw "HEADER-REDACTION-FORM-ERROR", "the forms of the sensitive values could not be built";
                }
                return {
                    "ctx": redaction_cache.ctx,
                    "sources": sources,
                    # the redaction of the same header options with the same forms gives the same result
                    "out": redaction_cache.hdr_in === hdr_in ? redaction_cache.hdr_out : NOTHING,
                };
            }
        }
        hash<auto> ctx;
        try {
            ctx = AbstractConnection::collectHeaderRedactionContext(sources);
        } catch (hash<ExceptionInfo> ex) {
            # only a failure that the values themselves cause is kept: the same values fail in the same way; after
            # an unexpected error, the forms are built again on the next call
            if (ex.err == "HEADER-REDACTION-FORM-LIMIT" || ex.err == "HEADER-REDACTION-UNSUPPORTED-VALUE") {
                AutoLock al(redaction_cache_lock);
                redaction_cache = {"sources": sources, "failed": True};
            }
            rethrow;
        }
        AutoLock al(redaction_cache_lock);
        redaction_cache = {"sources": sources, "ctx": ctx};
        return {"ctx": ctx, "sources": sources};
    }

    #! Keeps the header options redacted with the forms of the sensitive values (see getHeaderRedactionContext())
    /** They are kept only if the forms were built from \a sources: the forms that are kept now, as the sensitive
        values did not change in the meantime
    */
    private:internal storeRedactedHeaderOptions(hash<auto> sources, hash<auto> hdr_in, hash<auto> hdr_out) {
        AutoLock al(redaction_cache_lock);
        if (redaction_cache.ctx && redaction_cache.sources === sources) {
            redaction_cache.hdr_in = hdr_in;
            redaction_cache.hdr_out = hdr_out;
        }
    }

    #! Returns the value of a header option to show (see redactHeaderOptions())
    private:internal static auto redactHeaderOption(auto raw, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (raw.typeCode() == NT_STRING) {
            if (!raw.val()) {
                return raw;
            }
            if (!AbstractConnection::chargeRedactionWork(\budget, \work, raw.size() + 1)) {
                return RedactedValue;
            }
            # literal values only: showing an option reads no file or URL of a placeholder and runs no %EVAL=; a text
            # with one raises LITERAL-VALUE-ERROR, and the option is redacted as a whole, as for any error (qore#9695)
            raw = parse_to_qore_literal_value(raw);
        }
        if (raw.typeCode() != NT_HASH) {
            return RedactedValue;
        }
        # the names first: an option whose names cannot all be shown is redacted as a whole
        if (!AbstractConnection::chargeRedactionWork(\budget, \work, raw.size() + 1)) {
            return RedactedValue;
        }
        # each name pays for itself: the units of the names were only reserved
        budget += raw.size();
        work -= raw.size();
        foreach string name in (keys raw) {
            if (!AbstractConnection::headerTextShown(name, ctx, \budget, \work)) {
                return RedactedValue;
            }
        }
        hash<auto> safe_hdrs = {};
        foreach hash<auto> i in (raw.pairIterator()) {
            if (isSensitiveHeader(i.key, ctx.extra_headers)
                    || !AbstractConnection::headerValueShown(i.value, ctx, \budget, \work)) {
                safe_hdrs{i.key} = RedactedValue;
            } else {
                safe_hdrs{i.key} = i.value;
            }
        }
        return safe_hdrs;
    }

    #! Redacts credential values carried in header options declared by the connection scheme
    /** Fails closed: a header value is shown only if it is \c NOTHING or \c NULL, or a boolean, integer, float, date or
        string, or a list of them, whose text headerTextShown() shows: for a connection with sensitive values, text
        in the safe set (see textInSafeSet()) that neither equals nor holds a form of a sensitive value (see
        collectHeaderRedactionContext()); any other value (binary, number, hash, object, a list in a list, text with
        other characters) is redacted without being looked at.  The work of one call has a fixed budget
        (@ref MaximumHeaderRedactionWork) that all the options, names, values and elements share: a value that the
        budget does not cover is redacted, and an option whose names it does not cover is redacted as a whole.
        Never throws: an option whose check fails is redacted as a whole.

        @param opts the options
        @param header_opts the header options present in \a opts
        @param ctx the forms of the sensitive values (see getHeaderRedactionContext()); if missing, the header options
        are redacted as a whole
    */
    private:internal static *hash<auto> redactHeaderOptions(*hash<auto> opts, list<string> header_opts,
            *hash<auto> ctx) {
        if (!opts) {
            return opts;
        }
        int budget = MaximumHeaderRedactionWork;
        int work = 0;
        foreach string hdr_opt in (header_opts) {
            if (!exists opts{hdr_opt}) {
                continue;
            }
            if (!ctx) {
                opts{hdr_opt} = RedactedValue;
                continue;
            }
            try {
                opts{hdr_opt} = AbstractConnection::redactHeaderOption(opts{hdr_opt}, ctx, \budget, \work);
            } catch () {
                opts{hdr_opt} = RedactedValue;
            }
        }
%ifdef QoreDebug
        AbstractConnection::addRedactionOps(work);
%endif
        return opts;
    }

    #! Returns the options of the connection without the values of its sensitive options
    /** Used for the information (getInfo() without the \c with_passwords option) and the ping results of the
        connection: the base implementation removes the options that the connection scheme declares sensitive and, for
        schemes that declare \c headers or \c ping_headers, redacts credential header values in those options
        (qore#7017, qore#7070, qore#8619): a header value is shown only if it is plain ASCII text without the
        characters that introduce escapes and encodings (or a boolean, integer, float or date, or a list of such
        values) that holds no form of a sensitive value, and only as far as a fixed budget of work covers it; every
        other value is redacted (see redactHeaderOptions()); the forms are built when the sensitive values of the
        connection change, not on every call (see getHeaderRedactionContext()); then the password of every URL that
        an option value is, or that a list or hash in it holds, is masked (see maskOptionUrls(); qore#9299), as
        the password of the connection's own URL is; a
        connection whose options can hold credentials that its scheme does not declare reimplements it, and calls
        the base implementation to remove the declared ones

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
        # a scheme may have no options
        list<string> sensitive = (select keys scheme.options, scheme.options{$1}.sensitive) ?? ();
        if (!present_hdr_opts) {
            return opts ? AbstractConnection::maskOptionUrls(opts - sensitive) : opts;
        }
        hash<auto> hdr_in = opts{present_hdr_opts};
        *hash<auto> red;
        try {
            red = getHeaderRedactionContext(sensitive, opts, hdr_in);
        } catch () {
            # fail closed: without the forms of the sensitive values, the header options are redacted as a whole
        }
        opts -= sensitive;
        if (red.out) {
            return AbstractConnection::maskOptionUrls(opts + red.out);
        }
        opts = AbstractConnection::redactHeaderOptions(opts, present_hdr_opts, red.ctx);
        if (red.ctx) {
            storeRedactedHeaderOptions(red.sources, hdr_in, opts{present_hdr_opts});
        }
        # a header value that holds no form of a sensitive value is shown, and can be a URL with a password
        return AbstractConnection::maskOptionUrls(opts);
    }

    #! Returns the names of the headers of the header options whose values the information of the connection redacts
    /** A header of the \c headers or \c ping_headers option whose value the information of the connection
        (getInfo() without the \c with_passwords option) does not show as it is, because the value holds a form of a
        sensitive value, has characters that the check does not look through, or cannot be checked (see
        getSafeOptions()), can carry a credential: a connection gives these headers to its clients to redact, so that
        where the diagnostics of the clients, such as their request debug log, show the request headers, they redact
        the values that its information redacts (qore#8748).

        Fails closed: if getSafeOptions() fails, every header of the header options is returned.  A header option
        that is not a hash (which a scheme that declares it a hash never has) gives no names, and a header whose name
        no header can have (an empty name or one with a control character, which cannot be sent) is left out.

        The names are taken from the options of the connection, which its information shows; a subclass that adds
        headers to the options of its clients itself declares them for its clients.

        @return the lower-case names of the headers whose values the information of the connection redacts, or
        @ref nothing if there are none

        @since ConnectionProvider 3.9
    */
    private *list<string> getRedactedHeaderNames() {
        bool present;
        foreach string hdr_opt in (HeaderOptionNames) {
            if (opts{hdr_opt}.typeCode() == NT_HASH && opts{hdr_opt}) {
                present = True;
                break;
            }
        }
        if (!present) {
            return;
        }
        *hash<auto> safe;
        try {
            safe = getSafeOptions(opts);
        } catch () {
            # fail closed: every header of the header options is redacted
        }
        hash<string, bool> rv = {};
        foreach string hdr_opt in (HeaderOptionNames) {
            auto val = opts{hdr_opt};
            if (val.typeCode() != NT_HASH) {
                continue;
            }
            auto shown = safe{hdr_opt};
            # an option redacted as a whole (or removed) redacts every header in it
            bool whole = shown.typeCode() != NT_HASH;
            foreach hash<auto> i in (val.pairIterator()) {
                if (!i.key.val() || i.key =~ /[[:cntrl:]]/) {
                    continue;
                }
                if (whole || !shown.hasKey(i.key) || shown{i.key} !== i.value) {
                    rv{i.key.lwr()} = True;
                }
            }
        }
        return rv ? keys rv : NOTHING;
    }

    #! Builds all forms of the sensitive values of a connection for credential-derived header detection (qore#9536)
    /** Unlike collectHeaderRedactionContext(), forms with characters outside the safe set (such as \c '+', \c '%',
        \c '=', or non-ASCII bytes) are kept, and percent-encoded forms are included directly, so that a header value
        carrying a credential in any of those encodings is distinguished from a non-credential header value that was
        redacted only for a character outside the safe set (such as \c "application/vnd.test+json").

        @param sources the sensitive values (see collectHeaderRedactionSources())

        @return a hash with \c secrets, \c eq, \c re, \c long, and \c extra_headers
    */
    private:internal static hash<auto> collectCredentialValueContext(hash<auto> sources) {
        hash<string, bool> eq = {};
        hash<string, bool> found = {};
        int form_bytes = 0;
        code charge = sub (int n) {
            form_bytes += n;
            if (form_bytes > MaximumHeaderRedactionFormBytes) {
                throw "HEADER-REDACTION-FORM-LIMIT", sprintf("the forms of the sensitive values take more than %d "
                    "bytes", MaximumHeaderRedactionFormBytes);
            }
        };
        code add_text = sub (string t, bool sub_ok) {
            # Qore hash keys (and HTTP header values) cannot contain NUL bytes (e.g. raw UTF-16 bytes)
            if (!t.size() || t.find("\0") >= 0) {
                return;
            }
            string l = t.lwr();
            if (!eq{l}) {
                charge(l.size());
                eq{l} = True;
            }
            if (sub_ok && t.size() >= MinimumRedactedSecretLength) {
                found{l} = True;
            }
        };
        code add_b64 = sub (binary b, bool sub_ok) {
            string padded = make_base64_string(b);
            string unpadded = regex_subst(padded, "=+$", "");
            add_text(unpadded, sub_ok);
            add_text(replace(replace(unpadded, "+", "-"), "/", "_"), sub_ok);
            if (!sub_ok) {
                if (padded != unpadded) {
                    add_text(padded, False);
                    add_text(replace(replace(padded, "+", "-"), "/", "_"), False);
                }
                return;
            }
            foreach int off in (xrange(3)) {
                binary pb = off ? (off == 1 ? <00> : <0000>) + b : b;
                string enc = regex_subst(make_base64_string(pb), "=+$", "");
                int full = (8 * pb.size()) / 6;
                int start = (0, 2, 3)[off];
                if (full - start >= MinimumRedactedSecretLength) {
                    string t = enc.substr(start, full - start);
                    add_text(t, True);
                    add_text(replace(replace(t, "+", "-"), "/", "_"), True);
                }
            }
        };
        code add_bytes = sub (binary b) {
            if (!b.size()) {
                return;
            }
            bool sub_ok = b.size() >= MinimumRedactedSecretLength;
            charge(b.size());
            add_text(byteString(b), sub_ok);
            add_b64(b, sub_ok);
            add_text(make_hex_string(b), sub_ok);
        };
        code add_canonical = sub (hash<auto> cf) {
            foreach binary b in (cf.eight) {
                add_bytes(b);
                bool sub_ok = b.size() >= MinimumRedactedSecretLength;
                string b64 = make_base64_string(b);
                string unpadded = regex_subst(b64, "=+$", "");
                foreach string t in ((percentForm(b), percentForm(b, True), percentForm(b, False, True))) {
                    add_text(t, sub_ok);
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
                foreach string t in ((b64, unpadded, replace(replace(unpadded, "+", "-"), "/", "_"))) {
                    charge(t.size());
                    add_b64(binary(t), sub_ok);
                }
            }
            foreach string k in (("le", "be", "bom_le", "bom_be")) {
                if (exists cf{k}) {
                    add_bytes(cf{k});
                }
            }
        };
        code distinct_forms = list<hash<auto>> sub (list<auto> values) {
            list<hash<auto>> rv = ();
            hash<string, bool> seen = {};
            foreach auto v in (values) {
                *hash<auto> cf = AbstractConnection::headerRedactionSecretForms(v);
                if (!cf) {
                    continue;
                }
                string k = make_base64_string(cf.eight[0]);
                if (!seen{k}) {
                    seen{k} = True;
                    push rv, cf;
                }
            }
            return rv;
        };
        code url_values = list<hash<auto>> sub (auto v) {
            if (v.typeCode() != NT_STRING || !v.val()) {
                return ();
            }
            list<hash<auto>> rv = (canonicalForms(v),);
            try {
                string d = decode_url(v);
                if (d.val()) {
                    push rv, canonicalForms(d);
                }
            } catch () {
                push rv, canonicalBytesForms(percentDecodeOnce(v));
            }
            return rv;
        };

        foreach hash<auto> cf in (distinct_forms(sources.secrets)) {
            add_canonical(cf);
        }
        list<hash<auto>> passwords = distinct_forms(sources.passwords) + url_values(sources.url_password);
        foreach hash<auto> cf in (passwords) {
            add_canonical(cf);
        }

        hash<string, bool> seen_pair = {};
        code add_pair = sub (binary pair) {
            string k = make_base64_string(pair);
            if (!seen_pair{k}) {
                seen_pair{k} = True;
                add_bytes(pair);
            }
        };
        code add_pairs = sub (list<hash<auto>> users, list<hash<auto>> pws, bool pct) {
            foreach hash<auto> u in (users) {
                foreach hash<auto> pw in (pws) {
                    foreach binary ub in (u.eight) {
                        foreach binary pb in (pw.eight) {
                            add_pair(ub + <3a> + pb);
                            if (pct) {
                                add_pair(binary(percentForm(ub) + ":" + percentForm(pb)));
                            }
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
        };
        if (passwords) {
            add_pairs(distinct_forms(sources.usernames) + url_values(sources.url_username), passwords, False);
        }
        if (sources.client_secrets) {
            add_pairs(distinct_forms(sources.client_ids), distinct_forms(sources.client_secrets), True);
        }

        hash<string, bool> extra_headers = {};
        foreach auto h in (sources.extra) {
            if (h.typeCode() == NT_STRING && h.val()) {
                extra_headers{h.lwr()} = True;
            }
        }

        list<string> forms = sort(keys found, int sub (string a, string b) { return a.size() <=> b.size(); });
        list<string> in_re = ();
        int pattern_size = 0;
        list<string> long = ();
        foreach string f in (forms) {
            # keep any form with a backslash or non-printable-ASCII byte in long so \Q...\E is safe
            if (f =~ /^[\x20-\x5b\x5d-\x7e]+\z/ && f.size() <= MaximumRedactionRegexFormLength
                    && pattern_size + f.size() + 5 <= MaximumRedactionRegexPatternSize) {
                push in_re, "\\Q" + f + "\\E";
                pattern_size += f.size() + 5;
            } else {
                push long, f;
            }
        }
        return {
            "secrets": eq.size() > 0,
            "eq": eq,
            "re": in_re ? new Regex(in_re.join("|"), RE_Caseless) : NOTHING,
            "long": long,
            "extra_headers": extra_headers,
        };
    }

    #! Returns the cached unrestricted credential-matching context for this connection (see getCredentialHeaderNames())
    private:internal hash<auto> getCredentialValueContext(list<string> sensitive, *hash<auto> opts) {
        hash<auto> sources = AbstractConnection::collectHeaderRedactionSources(sensitive, opts, self.opts, orig_opts,
            urlh);
        {
            AutoLock al(redaction_cache_lock);
            if (credential_redaction_cache && credential_redaction_cache.sources === sources) {
                if (credential_redaction_cache.failed) {
                    throw "HEADER-REDACTION-FORM-ERROR", "the forms of the sensitive values could not be built";
                }
                return credential_redaction_cache.ctx;
            }
        }
        hash<auto> ctx;
        try {
            ctx = AbstractConnection::collectCredentialValueContext(sources);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "HEADER-REDACTION-FORM-LIMIT" || ex.err == "HEADER-REDACTION-UNSUPPORTED-VALUE") {
                AutoLock al(redaction_cache_lock);
                credential_redaction_cache = {"sources": sources, "failed": True};
            }
            rethrow;
        }
        AutoLock al(redaction_cache_lock);
        credential_redaction_cache = {"sources": sources, "ctx": ctx};
        return ctx;
    }

    #! Returns @ref True if a header text holds a form of a sensitive value (fail-closed on budget or encoding errors)
    private:internal static bool headerTextHoldsCredential(string s, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (!AbstractConnection::chargeRedactionWork(\budget, \work, s.size() + 1)) {
            return True;
        }
        try {
            string u = s.encoding() == "UTF-8" ? s : convert_encoding(s, "UTF-8");
            if (AbstractConnection::textHoldsForm(u, ctx, \budget, \work)) {
                return True;
            }
            # post-scheme credential (e.g. "Key <short-secret>") for secrets shorter than MinimumRedactedSecretLength
            if (u =~ /^\S+\s+\S/) {
                string cred = regex_subst(u, "^\\S+\\s+", "");
                if (ctx.eq{cred.lwr()}) {
                    return True;
                }
            }
            *string joined = AbstractConnection::joinedHexText(u);
            if (joined && (!AbstractConnection::chargeRedactionWork(\budget, \work, joined.size() + 1)
                    || AbstractConnection::textHoldsForm(joined, ctx, \budget, \work))) {
                return True;
            }
            # percent-decoded form catches any percent-encoding variant (e.g. encode_url(s, True) encoding '~')
            if (u =~ /%[0-9a-fA-F]{2}/) {
                string decoded = AbstractConnection::byteString(AbstractConnection::percentDecodeOnce(u));
                if (decoded != u && (!AbstractConnection::chargeRedactionWork(\budget, \work, decoded.size() + 1)
                        || AbstractConnection::textHoldsForm(decoded, ctx, \budget, \work))) {
                    return True;
                }
            }
            return False;
        } catch () {
            # fail closed
        }
        return True;
    }

    #! Returns @ref True if a scalar header value holds a credential form (fail-closed for unsupported types)
    private:internal static bool headerScalarHoldsCredential(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return !AbstractConnection::chargeRedactionWork(\budget, \work, 1);
            case NT_STRING:
                return AbstractConnection::headerTextHoldsCredential(v, ctx, \budget, \work);
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_DATE:
                try {
                    return AbstractConnection::headerTextHoldsCredential(string(v), ctx, \budget, \work);
                } catch () {
                    # fail closed
                }
                return True;
        }
        return True;
    }

    #! Returns @ref True if a header value (scalar or list) holds a credential form
    private:internal static bool headerValueHoldsCredential(auto v, hash<auto> ctx, reference<int> budget,
            reference<int> work) {
        if (v.typeCode() != NT_LIST) {
            return AbstractConnection::headerScalarHoldsCredential(v, ctx, \budget, \work);
        }
        if (!AbstractConnection::chargeRedactionWork(\budget, \work, v.size() + 1)) {
            return True;
        }
        budget += v.size();
        work -= v.size();
        foreach auto elem in (v) {
            if (AbstractConnection::headerScalarHoldsCredential(elem, ctx, \budget, \work)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the names of the headers of the header options whose values are credential-derived
    /** A subset of @ref getRedactedHeaderNames(): includes every redacted header whose name is sensitive, whose
        value carries a URL password, or whose value matches a form of a sensitive option of the connection (in raw,
        base64, hex, percent-encoded, or user:password form), while excluding headers that were redacted only because
        their value contains a character outside the safe set (such as \c "application/vnd.test+json").

        Clients use this list to scrub echoed credential-derived header values from error messages, exception bodies,
        and logs (qore#9536).

        Fails closed: if @ref getSafeOptions() or form construction fails, or if the work budget is exhausted, the
        affected headers are included.

        @return the lower-case names of the headers whose values are credential-derived, or @ref nothing if there are
        none

        @since ConnectionProvider 3.9
    */
    private *list<string> getCredentialHeaderNames() {
        bool present;
        foreach string hdr_opt in (HeaderOptionNames) {
            if (opts{hdr_opt}.typeCode() == NT_HASH && opts{hdr_opt}) {
                present = True;
                break;
            }
        }
        if (!present) {
            return;
        }
        *hash<auto> safe;
        bool safe_failed = False;
        try {
            safe = getSafeOptions(opts);
        } catch () {
            # fail closed: every header of the header options is treated as credential-derived
            safe_failed = True;
        }
        list<hash<auto>> candidates = ();
        foreach string hdr_opt in (HeaderOptionNames) {
            auto val = opts{hdr_opt};
            if (val.typeCode() != NT_HASH) {
                continue;
            }
            auto shown = safe{hdr_opt};
            bool whole = safe_failed || shown.typeCode() != NT_HASH;
            foreach hash<auto> i in (val.pairIterator()) {
                if (!i.key.val() || i.key =~ /[[:cntrl:]]/) {
                    continue;
                }
                if (whole || !shown.hasKey(i.key) || shown{i.key} !== i.value) {
                    push candidates, {"key": i.key, "lkey": i.key.lwr(), "value": i.value};
                }
            }
        }
        if (!candidates) {
            return;
        }
        if (safe_failed) {
            hash<string, bool> rv = {};
            foreach hash<auto> c in (candidates) {
                rv{c.lkey} = True;
            }
            return keys rv;
        }
        hash<ConnectionSchemeInfo> scheme = getConnectionSchemeInfo();
        list<string> sensitive = (select keys scheme.options, scheme.options{$1}.sensitive) ?? ();
        *hash<auto> cred_ctx;
        try {
            cred_ctx = getCredentialValueContext(sensitive, opts);
        } catch () {
            # fail closed: cannot build forms, treat all redacted headers as credential-derived
            hash<string, bool> rv = {};
            foreach hash<auto> c in (candidates) {
                rv{c.lkey} = True;
            }
            return keys rv;
        }
        int budget = MaximumHeaderRedactionWork;
        int work = 0;
        hash<string, bool> rv = {};
        foreach hash<auto> c in (candidates) {
            if (rv{c.lkey}) {
                continue;
            }
            if (isSensitiveHeader(c.key, cred_ctx.extra_headers)
                    || AbstractConnection::maskUrlUserInfo(c.value, 0) !== c.value
                    || (cred_ctx.secrets
                        && AbstractConnection::headerValueHoldsCredential(c.value, cred_ctx, \budget, \work))) {
                rv{c.lkey} = True;
            }
        }
        return rv ? keys rv : NOTHING;
    }

    #! Returns the options given with the password of every URL in their values masked
    /** A string that can be a URL with a password (one with a \c ":" before an \c "@", as
        \c "scheme://user:password@host..." and \c "user:password@host..." have) is returned as
        @ref Qore::get_masked_url() "get_masked_url()" gives it: \c "http://user:<masked>@host" for a URL, as the URL
        of the connection is shown, and \c "<masked>" for a value that it cannot read as one; the strings and hash keys
        of the lists and hashes of an option value are masked in the same way, and a list or hash nested more than 15
        levels inside an option value is replaced by \c "<masked>", as is a string that cannot be searched because it
        is not valid in its encoding, and a binary value that holds a \c ":" before an \c "@"; other values, objects
        among them, are returned as they are; two keys of a hash that are masked to the same text are both kept (see
        maskUrlHash())

        Only passwords are masked, as in the URL of the connection: a URL with a user name and no password (as
        \c "http://token@host") is shown as it is; text that is no URL but has a \c ":" before an \c "@" (as
        \c "mailto:user@example.com") is masked as well (qore#9299)

        @param opts the options to mask

        @return the options given with the password of every URL in their values masked

        @since ConnectionProvider 3.2
    */
    private:internal static hash<auto> maskOptionUrls(hash<auto> opts) {
        return map {$1.key: AbstractConnection::maskUrlUserInfo($1.value, 0)}, opts.pairIterator();
    }

    #! Returns the string given with the password of the URL that it can be masked, see maskOptionUrls()
    /** @param str the string to mask

        @return the string given with the password of the URL that it can be masked

        @since ConnectionProvider 3.2
    */
    private:internal static string maskUrlString(string str) {
        try {
            int colon = str.find(":");
            return (colon >= 0 && str.find("@", colon + 1) > colon) ? get_masked_url(str) : str;
        } catch () {
            # fail closed: a string that cannot be searched (one that is not valid in its encoding) is not shown
            return "<masked>";
        }
    }

    #! Returns the value given with the password of every URL in it masked
    /** See maskOptionUrls()

        @param v the value to mask
        @param depth the number of lists and hashes that hold the value inside its option value

        @return the value given with the password of every URL in it masked

        @since ConnectionProvider 3.2
    */
    private:internal static auto maskUrlUserInfo(auto v, int depth) {
        switch (v.typeCode()) {
            case NT_STRING:
                return AbstractConnection::maskUrlString(v);
            case NT_BINARY:
                {
                    # every byte is a character in ISO-8859-1; a binary value that can hold a URL with a password is
                    # not shown
                    string str = binary_to_string(v, "ISO-8859-1");
                    int colon = str.find(":");
                    return (colon >= 0 && str.find("@", colon + 1) > colon) ? "<masked>" : v;
                }
            case NT_LIST:
                if (depth >= 16) {
                    return "<masked>";
                }
                return map AbstractConnection::maskUrlUserInfo($1, depth + 1), v;
            case NT_HASH:
                if (depth >= 16) {
                    return "<masked>";
                }
                return AbstractConnection::maskUrlHash(v, depth + 1);
        }
        return v;
    }

    #! Returns the hash given with the password of every URL in its keys and values masked
    /** Two keys that are masked to the same text are both kept: the second is given the suffix \c " (2)" (\c " (3)",
        and so on, to the first one that no key of the hash given or of the result has), so that no entry is dropped,
        and a key that is its own masked form is never renamed

        @param h the hash to mask
        @param depth the number of lists and hashes that hold the values of the hash inside their option value

        @return the hash given with the password of every URL in its keys and values masked

        @since ConnectionProvider 3.3
    */
    private:internal static hash<auto> maskUrlHash(hash<auto> h, int depth) {
        hash<auto> rv = {};
        foreach hash<auto> i in (h.pairIterator()) {
            string key = AbstractConnection::maskUrlString(i.key);
            # a masked key gives way to a key that the hash has as it is, and to one that the result has already
            if (key != i.key && h.hasKey(key) || rv.hasKey(key)) {
                string base = key;
                int n = 2;
                do {
                    key = sprintf("%s (%d)", base, n++);
                } while (h.hasKey(key) || rv.hasKey(key));
            }
            rv{key} = AbstractConnection::maskUrlUserInfo(i.value, depth);
        }
        return rv;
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

        @throw PERMISSION-DENIED the connection is an @ref FtpConnection, an @ref HttpConnection or a
        @ref FilesystemConnection, whose clients this module's code creates, and the calling code is restricted from
        the functional domain of its clients (\c NETWORK or \c FILESYSTEM) and was not lent the connection (see
        checkCallerClientDomains(); qore#6954)

        @since %ConnectionProvider 3.1 a connection that is made marks the connection up
    */
    object get(bool connect = True, *hash<auto> rtopts) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the module's code creates the clients of its own connection classes only for code that may use their
        # domains itself, or that the connection was lent to (qore#6954)
        checkCallerClientDomains(getModuleClientDomains());
        # the HTTP client that the connection creates for restricted code that was lent the connection is the
        # creator's, bound to its target (qore#7262); a caller that is not restricted from NETWORK takes a proof of its
        # own, so no restricted code that runs while it calls (a callback, for example) can take the connection's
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
        AbstractConnection src = getLentTargetSourceIntern(rtopts);
        if (!connect) {
            try {
                object o = src.getReadCaSource(True, rtopts).getImpl(False, rtopts);
                delegateClientLogger(src, o);
                postProcess(o);
                return o;
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }

        on_exit
            last_check = now_us();

        # issue #4852: a connection that cannot be made does not mark the connection down; only a failed ping does

        try {
            object o = src.getReadCaSource(True, rtopts).getImpl(True, rtopts);
            delegateClientLogger(src, o);
            postProcess(o);
            # issue #7236: a connection made with the connection proves that it is up
            handleConnected();
            return o;
        } catch (hash<ExceptionInfo> ex) {
            setErrorStatus(ex);
            throwPathError(ex);
            rethrow;
        }
    }

    #! Lets the sandboxed code that a client is created for change the logger of the client (qore#9623)
    /** The client that the connection's code creates for sandboxed code (such as code that was lent the connection)
        is created by trusted code, so the owner rule of @ref Logger::LoggerWrapper::setLogger()
        "LoggerWrapper::setLogger()" would refuse that code a logger of its own for it: the code holds the client, and
        may change its logger if its class inherits @ref Logger::LoggerOwnerDelegation "LoggerOwnerDelegation", as
        @ref Logger::LoggerWrapper "LoggerWrapper" and the REST clients do (see
        @ref Logger::LoggerOwnerDelegation::delegateLoggerToCaller() "LoggerOwnerDelegation::delegateLoggerToCaller()");
        the connection itself, and the other state of the client, stay
        protected.  Only a client that the code of a connection class of a %Program that is not sandboxed creates is
        delegated: the code of a connection class of a sandboxed %Program could return any object that it holds (such
        as a client that trusted code created for another sandbox).  A connection class returns from getImpl() and
        getAsyncImpl() an object that it creates for the call, or one that it shares with every caller (which is then
        delegated to none of them, also when the host gets it, and gets back the logger that it had when it was
        delegated), never one that the caller chose (such as an object given in an option)
    */
    private:internal static delegateClientLogger(AbstractConnection src, object o) {
        if (o instanceof Logger::LoggerOwnerDelegation && !SandboxManager::isFromSandboxedProgram(src)) {
            Logger::LoggerOwnerDelegation::delegateLoggerToCaller(o);
        }
    }

    #! returns an async-I/O-capable connection object
    /** Calls @ref getAsyncImpl() to acquire a connection object that uses non-blocking,
        multiplexed I/O (e.g., HTTP/2, HTTP/3, or HTTP/1.1 via \c HttpClientIo).
        The first connection notification does not keep this object alive. If the object is gone when the
        client submits its first request, the notification silently skips the status update.

        @param connect if @ref True "True" then the connection should be returned connected
        @param rtopts runtime options for connection acquisition

        @return the async-I/O-capable connection object

        @throw CONNECTION-ASYNC-UNSUPPORTED if the connection type does not support async I/O
        (the base class implementation throws this; subclasses override @ref getAsyncImpl()
        to provide the async variant)
        @throw PERMISSION-DENIED the async client is, or creates, an \c HttpClientIo connection manager (the async
        clients of HTTP and REST connections, for example), the calling code was lent the connection and is
        restricted from the \c NETWORK functional domain (see @ref isRestrictedBorrower()), and the connection's
        current target or proxy is not the creator's: the manager is the creator's, bound to the creator's target
        (qore#7262, qore#7862)
        @throw PERMISSION-DENIED the connection is an @ref FtpConnection, an @ref HttpConnection or a
        @ref FilesystemConnection, whose clients this module's code creates, and the calling code is restricted from
        the functional domain of its clients (\c NETWORK or \c FILESYSTEM) and was not lent the connection (see
        checkCallerClientDomains(); qore#6954)

        @since ConnectionProvider 2.2

        @see getAsyncImpl()
    */
    object getAsync(bool connect = True, *hash<auto> rtopts) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the module's code creates the async clients of its own connection classes only for code that may use their
        # domains itself, or that the connection was lent to, as get() (qore#6954)
        checkCallerClientDomains(getModuleClientDomains());
        # the HTTP client that the connection creates for restricted code that was lent the connection is the
        # creator's, bound to its target (qore#7262); a caller that is not restricted from NETWORK takes a proof of its
        # own, so no restricted code that runs while it calls (a callback, for example) can take the connection's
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
        AbstractConnection src = getLentTargetSourceIntern(rtopts);
        if (!connect) {
            try {
                object o = src.getReadCaSource(False, rtopts).getAsyncImpl(False, rtopts);
                delegateClientLogger(src, o);
                postProcess(o);
                watchFirstConnection(o);
                return o;
            } catch (hash<ExceptionInfo> ex) {
                throwPathError(ex);
                rethrow;
            }
        }

        try {
            object o = src.getReadCaSource(False, rtopts).getAsyncImpl(True, rtopts);
            delegateClientLogger(src, o);
            postProcess(o);
            # issue #7236: an async object does not prove that the connection is up, as async objects connect on
            # demand (getAsyncImpl() of the HTTP, REST and FTP connections ignores "connect"), so it is no check of
            # the connection and changes neither its state nor last_check; its first connection does (qore#7274)
            watchFirstConnection(o);
            return o;
        } catch (hash<ExceptionInfo> ex) {
            last_check = now_us();
            setErrorStatus(ex);
            throwPathError(ex);
            rethrow;
        }
    }

    #! Creates a connection manager for a plain-HTTP proxy ping, honoring lent-connection creator proofs (qore#9757)
    /** For a restricted borrower (see @ref isRestrictedBorrower()), checks the connection's target and proxy with
        @ref checkLentAsyncTarget() first and grants the connection's creator proof to the new manager so the borrower
        can ping a lent connection through its own proxy without being able to reach any other target or proxy.
    */
    final private HttpClientIo::HttpClientConnectionManager getProxyPingConnectionManager(string base_url,
            *hash<auto> http_opts, *Logger::LoggerInterface logger) {
        checkLentTarget();
        *HttpClientIo::HttpClientCreatorProofGrant grant;
        if (isRestrictedBorrower()) {
            checkLentAsyncTarget();
            *string proxy = http_opts.proxy.val() ? getLentTargetUrl(http_opts.proxy) : NOTHING;
            checkBorrowerTarget(getLentTargetUrl(base_url), proxy);
            if (creator_proof) {
                grant = creator_proof.grantNext();
            }
        }
        return HttpConnection::getAsyncConnectionManager(http_opts, logger, base_url);
    }

    # Returns the callback for the first connection of a client, which can outlive this connection (qore#10037). A
    # closure of an object does not keep the object alive, and calling it after the object was deleted raises
    # OBJECT-ALREADY-DELETED, as does code in it that uses the object when another thread deletes it meanwhile. The
    # callback is made in a static method, so that it is no closure of the connection itself and can handle that. The
    # same error of another object, while "probe" can still use the connection, is not hidden. No weak reference is
    # used, as the module would need %allow-weak-references, which a Program with locked parse options refuses in
    # Program::loadApplyToUserModule().
    private:internal static code<nothing()> firstConnectionCallback(code<nothing()> update, code<auto()> probe) {
        return sub () {
            try {
                update();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
                bool gone;
                try {
                    probe();
                } catch (hash<ExceptionInfo> ex0) {
                    gone = ex0.err == "OBJECT-ALREADY-DELETED";
                }
                if (!gone) {
                    rethrow;
                }
            }
        };
    }

    #! Records the path of the connection's URL as it was written, if environment variables were replaced in it
    /** The status of the connection then gives the path as it was written

        @param given the path as it was written
        @param used the path with the values of the environment variables

        @since %ConnectionProvider 3.26
    */
    final private setGivenPath(string given, string used) {
        given_path = given;
        used_path = used;
    }

    #! Raises an error that names a path in which environment variables were replaced as the calling code may get it
    /** Called with an error that was raised when a client or a poll operation was created from the connection's
        options.  Code that may not receive the values of the host gets the path as the option or the URL was written
        (see @ref Util::get_expanded_path_error() "get_expanded_path_error()").  Returns if the error can be given as it
        is; the caller then rethrows it.

        @param ex the error

        @since %ConnectionProvider 3.26
    */
    final private throwPathError(hash<ExceptionInfo> ex) {
        if (*hash<ExceptionInfo> e = getPathError(ex)) {
            throw e.err, e.desc, e.arg;
        }
    }

    #! Returns code that raises an error as throwPathError() does, for a client that reads the paths later
    /** The calling code decides what the errors of the client show, as another thread can use it, also after the
        connection was deleted.

        @return code that is called with an error, and returns if the error can be given as it is, or @ref nothing if
        the calling code may receive the values of the host, or no environment variables were replaced

        @since %ConnectionProvider 3.26
    */
    final private *code<nothing(hash<ExceptionInfo>)> getPathErrorCode() {
        if ((!given_opts && !exists given_path) || SandboxManager::callerMayReceiveHostSecrets()) {
            return;
        }
        return AbstractConnection::pathErrorCode(getGivenPaths());
    }

    #! Returns @ref True if the connection may decide what the errors of the given client show
    /** A connection that the host created may do this for each client that it returns.  A connection that restricted
        code created can return a client that this code was lent: it decides only for one that its own sandbox created.

        @param client a client that the connection returns

        @since %ConnectionProvider 3.26
    */
    final private bool mayGivePathErrorsTo(object client) {
        return creator_may_receive
            || (SandboxManager::isSandboxed() && SandboxManager::isObjectOwnedByCaller(client));
    }

    # a static method, so that the closure is none of the connection, and does not need it
    private:internal static code<nothing(hash<ExceptionInfo>)> pathErrorCode(GivenPaths paths) {
        return nothing sub (hash<ExceptionInfo> ex) {
            if (*hash<ExceptionInfo> e = paths.getError(ex)) {
                throw e.err, e.desc, e.arg;
            }
        };
    }

    #! Returns the poll operation, which raises its errors as throwPathError() does
    /** Called with a new poll operation that reads the files of the connection's options when it is continued; the
        code that creates the operation decides what its errors show, as another thread can continue it.

        The first call for an operation decides: if a connection returns the same operation again, all its users get
        these errors once code that may not receive the values of the host was given it.  If restricted code created
        the connection, the call has no effect on an operation that was created for the code of another %Program.

        @param op the new poll operation

        @return \a op

        @throw CONNECTION-VERSION-ERROR the operation cannot give its errors like this, as its module is too old

        @since %ConnectionProvider 3.26
    */
    final private AbstractPollOperation givePathErrors(AbstractPollOperation op) {
        if (given_opts && !SandboxManager::callerMayReceiveHostSecrets()) {
            if (!(op instanceof GivenPathsUser)) {
                # an operation of an older version of another module gives its errors as they are
                throw "CONNECTION-VERSION-ERROR", sprintf("class %y is from a version of its module that does not "
                    "support options with environment variables for this code", op.className());
            }
            cast<GivenPathsUser>(op).setGivenPaths(getGivenPaths(), !creator_may_receive);
        }
        return op;
    }

    #! Returns the error to give instead of one that names a path in which environment variables were replaced
    /** @param ex the error
        @param always return the error with the path as it was written also for code that may receive the values of
        the host: for the status of the connection, which other code can read later

        @return the error to give, or @ref nothing if the error can be given as it is
    */
    private:internal *hash<ExceptionInfo> getPathError(hash<ExceptionInfo> ex, bool always = False) {
        if ((!given_opts && !exists given_path) || (!always && SandboxManager::callerMayReceiveHostSecrets())) {
            return;
        }
        return getGivenPaths().getError(ex);
    }

    #! Returns the paths in which environment variables were replaced
    private:internal GivenPaths getGivenPaths() {
        return new GivenPaths(given_opts, used_opts, given_path, used_path);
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
        code<nothing()> cb = AbstractConnection::firstConnectionCallback(sub () {
            last_check = now_us();
            handleConnected();
        }, auto sub () {
            # reading a member raises OBJECT-ALREADY-DELETED if this object was deleted
            return last_check;
        });
        if (o instanceof HttpClientIo::HttpClientConnectionManager) {
            cast<HttpClientIo::HttpClientConnectionManager>(o).setFirstConnectionCallback(cb, creator_proof);
        } else if (o.hasCallableMethod("setFirstConnectionCallback")) {
            call_object_method(o, "setFirstConnectionCallback", cb, creator_proof);
        }
    }

    #! Calls the default post-processing code, if any, with the object created (see setPostProcessing())
    private:internal postProcess(object o) {
        # read here, as the code that the host set is used for every caller
        *code pp = default_post_processing;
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
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see checkSandboxAccess()

        This base class method throws a \c DATA-PROVIDER-ERROR exception by default; to support the data provider
        API, override this method in child classes; the version of a child class creates the data provider's client
        with get() or getAsync(), or calls getLentDataProviderSource() first, which make the access check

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
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see checkSandboxAccess()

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

        @throw PERMISSION-DENIED the connection is an @ref FtpConnection, an @ref HttpConnection or a
        @ref FilesystemConnection, and the calling code is restricted from the functional domain of its clients and
        was not lent the connection (see checkCallerClientDomains(); qore#6954)
        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see checkSandboxAccess()

        @since ConnectionProvider 1.7.1
    */
    object getPollImpl() {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        # the client is created by the module's code only for code that may use its domain (qore#6954)
        checkCallerClientDomains(getModuleClientDomains());
        # the client is handed to the caller as get()'s is: it is checked for code restricted from NETWORK (qore#7262)
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            checkLentClientTarget();
        }
        # the client is created from a private copy with the creator's target for restricted code (qore#7327)
        AbstractConnection src = getLentTargetSourceIntern().getReadCaSource(True);
        try {
            return src.getImpl(False);
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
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
        handlePingSuccessIntern(delta);
    }

    #! Handles a failed ping operation on the connection
    /** Marks the connection down: sets @ref up to @ref False "False" and @ref status to the error

        @param delta the duration of the ping
        @param ex the exception that the ping raised

    */
    handlePingFailed(date delta, hash<ExceptionInfo> ex) {
        handlePingFailedIntern(delta, ex);
    }

    #! Handles a failed ping operation on the connection
    /** Marks the connection down: sets @ref up to @ref False "False" and @ref status to \a err

        @param delta the duration of the ping
        @param err the error string

    */
    handlePingFailed(date delta, string err) {
        handlePingFailedIntern(delta, err);
    }

    #! Internal ping-success state update for ping() and subclass pingIntern() overrides (qore#9213)
    /** Subclasses that override \c pingIntern() should call this method instead of public @ref handlePingSuccess().
    */
    private:hierarchy handlePingSuccessIntern(date delta) {
        setState(True, "OK", False);
    }

    #! Internal ping-failure state update for ping() and subclass pingIntern() overrides (qore#9213)
    /** Subclasses that override \c pingIntern() should call this method instead of public @ref handlePingFailed().
    */
    private:hierarchy handlePingFailedIntern(date delta, hash<ExceptionInfo> ex) {
        # the status can be read by other code
        hash<ExceptionInfo> e = getPathError(ex, True) ?? ex;
        setState(False, sprintf("%s: %s", e.err, e.desc), True);
    }

    #! Internal ping-failure state update for ping() and subclass pingIntern() overrides (qore#9213)
    /** Subclasses that override \c pingIntern() should call this method instead of public @ref handlePingFailed().
    */
    private:hierarchy handlePingFailedIntern(date delta, string err) {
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
        # a scheme is not case sensitive: "DEEPSEEKS://" is the scheme "deepseeks://", and must not be taken for a
        # scheme without TLS, which would send the credentials of the connection in clear text
        string lscheme = scheme.lwr();
        *hash<auto> rmap = map {$1.value: $1.key}, info.base_scheme_map.pairIterator();
        if (*string real_scheme = rmap{lscheme}) {
            return real_scheme + url.substr(scheme.length());
        }
        # a scheme of this type has TLS if it ends in an "s" after the type; any other scheme, if it ends in an "s"
        bool ssl = lscheme.equalPartial(type) ? lscheme == type + "s" : (lscheme =~ /s$/);
        return (ssl ? "https" : "http") + url.substr(scheme.length());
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

    #! Returns @ref True if the connection's synchronous client reads its CA certificates when it is created
    /** Such a client of getImpl() and of the poll operations fails when it is created if the certificates cannot be
        read, also for a URL without TLS, and code that is restricted from the \c FILESYSTEM domain cannot create it
        with their paths, also if the connection's creator gave them; this implementation returns @ref False, and that
        of @ref HttpBasedConnection returns @ref True

        @since %ConnectionProvider 3.26
    */
    private bool syncClientNeedsFileAccess() {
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
    /** That is if it was lent the connection and is restricted from the \c NETWORK functional domain, as
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()" judges it.  The client
        or the connection manager that the connection creates for a restricted borrower is the creator's, bound to the
        creator's target (see getAsync() and HttpClientIo::HttpClientCreatorProof).

        @since %ConnectionProvider 3.1
    */
    final private bool isRestrictedBorrower() {
        return SandboxManager::isLentToRestricted(DOM_NETWORK);
    }

    #! Returns @ref True if the calling code may change the stored options of the connection through its methods
    /** Lending a connection authorizes the borrower to what it holds, its \c update_options callback included: a
        borrower may call the callback, and so change the options that the creator of the connection stores and that
        the host's later clients use (see @ref sandbox_lending_policy); a host that does not want that does not lend
        the connection.  This method decides only who may change the stored options through the methods of the
        connection, as with an OAuth2 token response
        (\c RestClient::AbstractRestConnection::processOAuth2TokenResponse()), who may replace or clear the callback
        (see \c checkUpdateOptionsCaller()), and who gets the host's logger with the options of a REST connection.
        The code of the %Program that created the connection may, also through library code that acts for it
        (library code is not a %Program of its own for
        @ref Qore::SandboxManager::getCallerProgramId() "SandboxManager::getCallerProgramId()"), as may other code that
        may receive the host's secrets (neither sandboxed nor restricted from external information), unless it was
        lent the connection and is restricted from the \c NETWORK functional domain (see isRestrictedBorrower());
        other code may not, and an unknown caller may not either

        @return @ref True if the calling code may change the stored options of the connection through its methods,
        replace or clear its \c update_options callback and get its logger

        @since ConnectionProvider 3.6
    */
    final private:hierarchy bool callerMayUpdateStoredOptions() {
        *int caller = SandboxManager::getCallerProgramId();
        if (exists caller && exists creator_program_id && caller == creator_program_id) {
            return True;
        }
        return SandboxManager::callerMayReceiveHostSecrets() && !isRestrictedBorrower();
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
        return getLentTargetSourceIntern(rtopts).getReadCaSource(False, rtopts);
    }

    #! Returns the object that a synchronous client is created from for the calling code
    /** As getLentTargetSource(); if the client is one that reads its CA certificates when it is created (see
        syncClientNeedsFileAccess()), certificates that cannot be read are an error here also for a URL without TLS,
        and code that may not give such a client the paths gets the client's own error

        @param rtopts the runtime options of the client

        @return the object to take the members that the client is created from

        @throw PERMISSION-DENIED as getLentTargetSource()

        @since %ConnectionProvider 3.26
    */
    final private AbstractConnection getLentSyncTargetSource(*hash<auto> rtopts) {
        return getLentTargetSourceIntern(rtopts).getReadCaSource(True, rtopts);
    }

    #! Returns the object to use for the calling code; its CA certificates are read by the clients created from it
    private:internal AbstractConnection getLentTargetSourceIntern(*hash<auto> rtopts) {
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

        It makes the same access check as get(), so an implementation of getDataProvider() that does not take the
        client with get() or getAsync() calls this method before it does anything else.

        @param constructor_options the constructor options of the data provider

        @return the object to take the members that the data provider is created from

        @throw APP-SANDBOX-ACCESS-DENIED the caller is sandboxed, and the connection's module registers an app with
        I/O that the sandbox does not control; see checkSandboxAccess()
        @throw PERMISSION-DENIED the calling code is restricted from a domain of the connection's clients, and the
        connection's members are not the ones that its creator set, or the constructor options can change the target

        @since %ConnectionProvider 3.1
    */
    final private AbstractConnection getLentDataProviderSource(*hash<auto> constructor_options) {
        # the common path is one call: only a sandboxed caller is checked
        if (SandboxManager::isRestricted()) {
            checkSandboxAccess(True);
        }
        AbstractConnection src = SandboxManager::isLentToRestricted(getConnectionDomainsImpl() | DOM_FILESYSTEM)
            ? getLentSource(constructor_options, "data provider option(s)")
            : self;
        return src.getReadCaSource(False, constructor_options);
    }

    #! Returns the object to create a client from that can read its CA certificates when it connects
    /** Under a sandbox file-system policy, such a client names the paths of its CA certificates in an error that no
        code of the connection sees.  If environment variables were replaced in them, and the calling code may not
        receive the values of the host, the certificates are read here instead, as the client reads them, and the
        client gets them as a trust store.  As every trust store, it implies the verification of the server, unless an
        option turns it off.

        Without such a policy, the connection is returned: the errors of its clients do not name the paths.  It is also
        returned for code that is restricted from the file system, but not from the network: it gets no client that
        reads the paths.

        @param sync @ref True for a synchronous client
        @param rtopts the runtime options of the client

        @return the connection, or a private copy with a trust store in place of the paths
    */
    private:internal AbstractConnection getReadCaSource(bool sync = False, *hash<auto> rtopts) {
        if (!(exists given_opts.ssl_ca_file || exists given_opts.ssl_ca_path)
            || SandboxManager::callerMayReceiveHostSecrets()
            # the clients of code that is restricted from the network as well read the paths that the connection's
            # creator gave, but for a synchronous client that is refused
            || (SandboxManager::isLentToRestricted(DOM_FILESYSTEM)
                && ((sync && syncClientNeedsFileAccess()) || !SandboxManager::isLentToRestricted(DOM_NETWORK)))
            || !getConnectionSchemeInfoImpl().options.ssl_trust_store) {
            return self;
        }
        try {
            bool changed;
            AbstractConnection c = copyWith(sub (AbstractConnection c) {
                # a certificate that the caller pins, or another trust setting of the caller, would be used without
                # the certificates that cannot be read
                changed = c.readCaPaths((sync && syncClientNeedsFileAccess()) || rtopts{TrustRuntimeOptions});
            });
            return changed ? c : self;
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
    }

    #! Replaces the paths of CA certificates in the options with a trust store; only on a private copy
    /** For a URL without TLS, certificates that cannot be read are no error: its client needs them only if it is
        redirected to a TLS server, or uses a TLS proxy.  It then refuses that server, as its trust store has no
        certificate, no certificate is pinned, and it verifies the server also if an option turned this off: a client
        that reads the certificates itself would fail there.

        @param strict @ref True if certificates that cannot be read are always an error

        @return @ref True if the options were changed, @ref False if a client can read the certificates itself
    */
    private:internal bool readCaPaths(bool strict) {
        bool rv = False;
        # each set of locations is read once
        hash<string, SSLTrustStore> stores;
        # the sets of locations that cannot be read
        hash<string, bool> unreadable;
        foreach string m in (getLentOptionMembers()) {
            hash<auto> o = self{m};
            # a location with a scheme, and data with a file, are read when a client is created, with errors that do
            # not name them
            if (o.ssl_ca_cert_data.val()
                || o.ssl_ca_file =~ /^[A-Za-z][A-Za-z0-9+.\-]*:\/\//) {
                continue;
            }
            string key = sprintf("%y", (o.ssl_ca_file, o.ssl_ca_path));
            *SSLTrustStore store = stores{key};
            if (!store) {
                try {
                    store = SSLTrustStore::fromCaLocations(o.ssl_ca_file, o.ssl_ca_path);
                } catch (hash<ExceptionInfo> ex) {
                    if ((ex.err != "SSLTRUSTSTORE-ERROR" && ex.err != "FILESYSTEM-ACCESS-DENIED")
                        || strict || !isPlainUrl()) {
                        rethrow;
                    }
                    store = SSLTrustStore::getEmpty();
                    unreadable{key} = True;
                }
            }
            if (store) {
                stores{key} = store;
                self{m} = AbstractConnection::withTrustStore(o, store, unreadable{key});
                rv = True;
            }
        }
        if (rv) {
            replaceCaPathsImpl(hash<auto> sub (hash<auto> o) {
                if (o.ssl_ca_cert_data.val()) {
                    return o;
                }
                string key = sprintf("%y", (o.ssl_ca_file, o.ssl_ca_path));
                *SSLTrustStore store = stores{key};
                return store ? AbstractConnection::withTrustStore(o, store, unreadable{key}) : o;
            });
        }
        return rv;
    }

    private:internal {
        # runtime options that change what a client trusts
        const TrustRuntimeOptions = ("ssl_pinned_cert", "ssl_verify_cert", "ssl_verify_mode", "accept_all_certs",
            "ssl_trust_store");
    }

    #! Returns the options with a trust store in place of the paths of CA certificates
    /** @param o the options
        @param store the certificates
        @param is_empty @ref True if the certificates could not be read: \a store then has none
    */
    private:internal static hash<auto> withTrustStore(hash<auto> o, SSLTrustStore store, *bool is_empty) {
        if (is_empty) {
            o.ssl_trust_store = store;
            # a pinned certificate would be accepted without the trust store
            remove o.ssl_pinned_cert;
            if (exists o.ssl_verify_cert) {
                o.ssl_verify_cert = True;
            }
        } else {
            # a trust store that is given takes precedence over the certificates that were read, as in a client
            o.ssl_trust_store = o.ssl_trust_store ?? store;
        }
        return o - ("ssl_ca_file", "ssl_ca_path");
    }

    #! Called on a private copy of the connection when the paths of CA certificates in its options were replaced
    /** A connection class that keeps a record of its options to compare them with the current ones makes the same
        replacement in the record; this implementation does nothing

        @param replace returns the options that are given to it with the same replacement; options with other paths are
        returned unchanged

        @since %ConnectionProvider 3.26
    */
    private replaceCaPathsImpl(code<hash<auto>(hash<auto>)> replace) {
    }

    #! Returns @ref True if the clients of the connection use HTTP or WebSocket without TLS
    private:internal bool isPlainUrl() {
        string u = real_url ?? url;
        *string scheme = (u =~ x/^([A-Za-z][A-Za-z0-9+.\-]*):\/\//)[0];
        if (!scheme) {
            return False;
        }
        scheme = scheme.lwr();
        if (scheme != "http" && scheme != "ws") {
            # the URL that the clients of an HTTP-based connection use
            u = AbstractConnection::getRealUrl(u, getConnectionSchemeInfoImpl(), getType());
            return u.equalPartial("http://") || u.equalPartial("ws://");
        }
        return True;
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

        @note The members of such a private copy are set in this method, before the copy methods of subclasses run: the
        copy method of a connection class must not set the connection's URLs or options.  The clients of code that was
        lent the connection are refused with a \c PERMISSION-DENIED error if it changes those that the connection's
        creator gave

        @since %ConnectionProvider 3.1
    */
    copy(AbstractConnection old) {
        if (creator_proof && SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            remove creator_proof;
        }
        # the copy keeps the forms of the sensitive values that it copied with its options, under a lock of its own
        redaction_cache_lock = new Mutex();
        # the copy that copyWith() makes; the copy method of another base class can copy other connections before
        if (connection_copy.set && connection_copy.source === old) {
            code set = remove connection_copy.set;
            connection_copy.copy = self.uniqueHash();
            set(self);
        }
    }

    #! Returns a private copy of the connection whose public members the given code sets
    /** The copy has the rule for changes made by code that was lent the connection (qore#9701), which applies to such
        code also in the methods of this class.  The members can hold objects, such as a trust store, so they are set
        while the copy is made, before the rule applies to it (see copy()).

        @param set the code that sets the members; it is called with the copy before the copy methods of the
        subclasses run
    */
    private:internal AbstractConnection copyWith(code set) {
        *hash<auto> outer = connection_copy;
        on_exit connection_copy = outer;
        connection_copy = {"source": self, "set": set};
        AbstractConnection rv = copy();
        # the members of another copy were set if a base class copied this connection in its copy method
        if (connection_copy.copy !== rv.uniqueHash()) {
            throw "CONNECTION-COPY-ERROR", sprintf("connection %y: a copy method of class %y copies the connection "
                "itself", name, self.className());
        }
        # the private copy creates the connection's clients: it keeps the creator's proof (see copy())
        rv.creator_proof = creator_proof;
        return rv;
    }

    #! Returns a private copy of the connection with the file path options that its creator set
    private:internal AbstractConnection getLentFilePathCopy(list<string> fpo) {
        # test hook (a debug build of the library only; see dbgSetLentTargetHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_lent_target_hook) {
            dbg_lent_target_hook(self);
        }
        AbstractConnection c = copyWith(sub (AbstractConnection c) {
            c.setLentFilePathOptions(fpo, creator_target);
        });
        # a copy method of a subclass has not set others
        c.checkLentFilePaths(fpo);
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
        AbstractConnection c = copyWith(sub (AbstractConnection c) {
            c.setLentTarget(creator_target);
        });
        # a copy method of a subclass has not set others
        c.checkLentTargetIntern();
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
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetLentTargetHook(*code<nothing(AbstractConnection)> hook) [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted from process control
        SandboxManager::checkProcessWideRegistrationOf("set the lent-target hook of connections", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the lent-target hook of connections from a context with restricted "
                "process control";
        }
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
        (see isRestrictedBorrower(), checkLentAsyncTarget() and checkLentNetworkTarget())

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
                "functional domain and may connect only to the target of a connection that unrestricted code "
                "created and lent to it", name);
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
    /** The status can be read by other code: a path in which environment variables were replaced is given as it was
        written, for any caller
    */
    private:internal setErrorStatus(hash<ExceptionInfo> ex) {
        if (*hash<ExceptionInfo> e = getPathError(ex, True)) {
            ex = e;
        }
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

    #! Returns @ref True "True" if this connection scheme treats the URL user name itself as a credential
    /** Subclasses for schemes where a token or key is carried in the user-name position of a URL override this
        method to return @ref True "True" so @ref getSafeUrl() masks the user name as \c "<masked>"

        @return @ref False "False" by default

        @since ConnectionProvider 3.28
    */
    private bool userNameIsCredential() {
        return False;
    }

    #! creates a "safe" URL string with no credentials, rebuilt from the parts of a parsed URL
    /** @param urlh a parsed hash (as returned from parseUrl())
        @return string with safe URL

        This base/default implementation expects the \c urlh as returned by @ref Qore::parse_url(); it rebuilds the
        URL from the parts of the hash, never from the text of the URL, by the rules of
        @ref connectionprovider_safe_urls "Safe Connection URLs":
        <tt>scheme://[user:&lt;masked&gt;\@]host[:port][path][?query][\#fragment]</tt>, with the values of sensitive
        query and \c ";" parameters masked, and a query, a fragment or a \c ";" parameter section that cannot be
        split unambiguously masked as a whole; \c "<masked>" is returned when @ref Qore::parse_url() "parse_url()"
        refuses the URL of the connection

        The public attribute \c safe_url is created from the \c url calling
        AbstractConnection::getSafeUrl(). Reimplement this method if your
        connection does not follow the standard URL format like:
        @code
scheme://user:pass@hostname:port/path
        @endcode
        A reimplementation that makes the safe URL without calling this method marks the connection as one with a
        URL syntax of its own: the \c url_hash of its information is then the hash that parseUrl() returns, without the
        \c password key, so parseUrl() returns a hash without credentials (or getInfo() is reimplemented too, as
        \c DbDataProvider::DatasourceConnection does), so that the \c url_hash agrees with the safe URL; a
        reimplementation that calls this method, as InvalidConnection does, keeps the \c url_hash of the base rules
    */
    private string getSafeUrl(hash<auto> urlh) {
        # the safe URL is made by the rules of the base class: the url_hash of the information is made by them too
        # (see getInfo(); qore#9317)
        own_safe_url = False;
        # a URL that parse_url() refuses is not given in any form, as the credentials in it cannot be found reliably
        # (qore#8959); a parseUrl() of a connection can accept a URL that parse_url() refuses (qore#9317)
        if (!AbstractConnection::isUrlParsed(self.url)) {
            return SafeUrlMask;
        }
        string url = AbstractConnection::buildSafeUrl(urlh, self.url, userNameIsCredential());
        # where get_masked_url() of the URL's text hides more than the password that parse_url() found in it, and
        # parse_url() found user information in it or the URL rebuilt from the parts shows the text that
        # get_masked_url() hides (ex: the path "/SECRET@host" of "http://u:x:8080/SECRET@host"), the URL is given as
        # get_masked_url() gives it, or as "<masked>" if that has a query, ";" parameters or a fragment, whose
        # sensitive values these rules mask and get_masked_url() does not (qore#9640)
        if (urlh == self.urlh
            && AbstractConnection::maskedTextRuleApplies(self.url, urlh, string sub () { return url; })) {
            string masked = get_masked_url(self.url);
            return masked =~ /[?;#]/ ? SafeUrlMask : masked;
        }
        # other parts than those of the connection's URL, such as those of the root directory that
        # FilesystemConnection gives (qore#7954), make a URL that is given as get_masked_url() gives it: "<masked>"
        # for one that parse_url() refuses, such as one with user information and no host; one with nothing after
        # the scheme is given as is (qore#8959)
        if (urlh != self.urlh && url != SafeUrlMask && url != get_masked_url_scheme(urlh.protocol) + "://") {
            return get_masked_url(url);
        }
        return url;
    }

    #! Returns the safe URL of a parsed URL hash by the rules of @ref connectionprovider_safe_urls (qore#9317)
    /** @param urlh a parsed URL hash, as @ref Qore::parse_url() returns it
        @param url_text the text of the URL that \a urlh was parsed from, if known: a host that can hold credentials
        is not masked if the strict reading of the text gives the same host (see getSafeUrlParts())

        @return the URL rebuilt from the parts of \a urlh, with no credentials; \c "<masked>" for a hash with no host
        and no path
    */
    private:internal static string buildSafeUrl(hash<auto> urlh, *string url_text, bool mask_userinfo = False) {
        if (!AbstractConnection::hasText(urlh.host) && !AbstractConnection::hasText(urlh.path)) {
            return SafeUrlMask;
        }
        LogUrlNameChecker work();
        hash<auto> h = AbstractConnection::getSafeUrlParts(urlh, work, url_text);
%ifdef QoreDebug
        AbstractConnection::addSafeUrlWork(work);
%endif
        # the scheme is given only if it is one: the text before the first "://" can hold the password of a URL
        # without a scheme (qore#8912)
        # the protocol of h: one that is not valid text is masked there; it differs from that of urlh only for a
        # hash of a getSafeUrl(hash) of a subclass, as one from parse_url() is valid text, and then the URL is given
        # as get_masked_url() gives it (see getSafeUrl(hash)), with a valid scheme from get_masked_url_scheme()
        # either way
        string scheme_url = get_masked_url_scheme(h.protocol) + "://";
        string url = scheme_url;
        bool has_user_or_pass;
        if (urlh.username) {
            url += mask_userinfo ? SafeUrlMask : h.username;
            has_user_or_pass = True;
        }
        if (urlh.password) {
            if (!mask_userinfo || !urlh.username) {
                url += ":" + SafeUrlMask;
            }
            has_user_or_pass = True;
        }
        if (has_user_or_pass) {
            url += "@";
        }
        # parse_url() returns an IPv6 address literal without its brackets (qore#8645)
        # (a host that a URL cannot have is masked, as the result is only displayed)
        url += format_safe_url_host(h.host);
        if (h.port) {
            url += ":" + h.port;
        }
        if (h.path && h.path != "/") {
            url += h.path;
        }
        return url;
    }

    #! Returns @ref True "True" if the safe URL of a URL is the result of get_masked_url() (qore#9640)
    /** @param url the text of the URL
        @param urlh the result of @ref Qore::parse_url() "parse_url()" for \a url
        @param safe returns the safe URL that the other rules make of \a urlh; called only if it is needed

        @return @ref True "True" if @ref Qore::get_masked_url() "get_masked_url()" of \a url hides more than its
        password (see maskedTextHidesMore()), and \a urlh has user information (a user name, a password, or a host
        that can hold credentials: see @ref Qore::get_masked_host() "get_masked_host()") or \a safe shows the
        hidden text; a URL without user information in this reading whose safe URL does not show it, such as
        <tt>https://h/v1/m:gen?email=a\@b</tt>, keeps the safe URL of the other rules
    */
    private:internal static bool maskedTextRuleApplies(string url, hash<auto> urlh, code<string()> safe) {
        bool userinfo = exists urlh.username || exists urlh.password
            || (urlh.host.typeCode() == NT_STRING && get_masked_host(urlh.host) == SafeUrlMask);
        # without user information in this reading, get_masked_url() can hide text of the safe URL only where an '@'
        # can end user information in another reading
        if (!userinfo && url.find("@") < 0) {
            return False;
        }
        string masked = get_masked_url(url);
        # get_masked_url() hides nothing (the case of most URLs)
        if (masked == url) {
            return False;
        }
        *string hidden = AbstractConnection::maskedTextHidden(url, masked, urlh.password);
        if (!exists hidden) {
            return False;
        }
        return userinfo || (hidden.val() && safe().find(hidden) >= 0);
    }

    #! Returns @ref True "True" if get_masked_url() of a URL hides more of its text than its password (qore#9640)
    /** @param url the text of the URL
        @param password the raw password that @ref Qore::parse_url() "parse_url()" found in it, if any

        @return @ref True "True" if the text that @ref Qore::get_masked_url() "get_masked_url()" hides, the text
        between the longest common prefix and the longest common suffix of \a url and of its result, is not exactly
        \a password (as HTTPClient decides it for its safe URL); fails safe: a password that cannot be told apart
        from the mask (ex: one that starts with \c '<'), and a mask that hides no text, give @ref True "True"; the
        texts are compared as bytes
    */
    private:internal static bool maskedTextHidesMore(string url, auto password) {
        string masked = get_masked_url(url);
        return masked != url && exists AbstractConnection::maskedTextHidden(url, masked, password);
    }

    #! Returns the text that get_masked_url() of a URL hides if it is more than its password (qore#9640)
    /** @param url the text of the URL
        @param masked the result of get_masked_url() for \a url, which differs from it
        @param password the raw password that @ref Qore::parse_url() "parse_url()" found in \a url, if any

        @return the hidden text (see maskedTextHidesMore()), which can be empty, or @ref nothing if it is exactly the
        password
    */
    private:internal static *string maskedTextHidden(string url, string masked, auto password) {
        binary u = binary(url);
        binary m = binary(masked);
        int prefix = 0;
        while (prefix < m.size() && prefix < u.size() && m[prefix] == u[prefix]) {
            ++prefix;
        }
        int suffix = 0;
        while (suffix < m.size() - prefix && suffix < u.size() - prefix
                && m[m.size() - 1 - suffix] == u[u.size() - 1 - suffix]) {
            ++suffix;
        }
        binary hidden = u.substr(prefix, u.size() - prefix - suffix);
        if (hidden.size() && password.typeCode() == NT_STRING && hidden == binary(password)) {
            return;
        }
        # the hidden bytes are a part of the text of the URL
        return hidden.toString(url.encoding());
    }

    #! Returns @ref True "True" if \a masked is \a url with no part or with parts of it masked (qore#9317)
    /** @param masked a safe URL
        @param url the safe URL that the rules make of the URL of the connection

        @return @ref True "True" if \a masked is \a url with zero or more substrings of it (also empty ones, as
        module-v8's TypeScriptAppRestConnection gives \c "?<masked>" for an empty query) replaced by
        \c "<masked>", so that \a masked shows nothing that \a url does not show: the parts of \a masked between
        its masks are found in \a url in order, each at the first place at or after the end of the one before it,
        the first one at its start and the last one at its end; @ref False "False" if a text cannot be converted to
        UTF-8 or \a masked is not valid text

        The texts are compared as UTF-8 bytes, so that the work is linear in their sizes (a character offset in a
        string with multibyte characters is found from its start); a valid UTF-8 text is found in another only at
        the boundaries of its characters
    */
    private:internal static bool isMaskedFormOf(string masked, string url) {
        binary m;
        binary u;
        try {
            # convert_encoding() refuses a text that is not valid, also one already in UTF-8: a part that is not
            # valid UTF-8 could be found inside a character
            m = binary(convert_encoding(masked, "UTF-8"));
            u = binary(convert_encoding(url, "UTF-8"));
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
        # the parts of masked between its masks, also empty ones
        binary mask = binary(SafeUrlMask);
        list<binary> parts = ();
        int start = 0;
        while (True) {
            int i = m.find(mask, start);
            if (i < 0) {
                push parts, m.substr(start);
                break;
            }
            push parts, m.substr(start, i - start);
            start = i + mask.size();
        }
        if (parts.size() == 1) {
            return m == u;
        }
        # the first part starts the URL, and the last one ends it
        if (u.substr(0, parts[0].size()) != parts[0]) {
            return False;
        }
        int pos = parts[0].size();
        for (int i = 1; i < parts.size() - 1; ++i) {
            # a mask stands for zero or more bytes
            if (!parts[i].size()) {
                continue;
            }
            int found = u.find(parts[i], pos);
            if (found < 0) {
                return False;
            }
            pos = found + parts[i].size();
        }
        binary last = parts.last();
        return u.size() - last.size() >= pos && u.substr(u.size() - last.size()) == last;
    }

    #! Masks a safe URL again by the rules of @ref connectionprovider_safe_urls (qore#9317)
    /** Used for the serialized safe URL of a deserialized connection that is not the safe URL that the rules make
        of its URL with parts of it masked, as one of data serialized before the rules: the result is used only if it
        is such a form (see isMaskedFormOf())

        @param url the safe URL to mask

        @return \a url masked by the rules; \c "<masked>" for a URL that @ref Qore::parse_url() "parse_url()" refuses
        or that is not valid text
    */
    private:internal static string remaskSafeUrl(*string url) {
        if (!exists url || url == SafeUrlMask) {
            return SafeUrlMask;
        }
        # a text that is not valid in its encoding or cannot be converted to UTF-8 is not shown (convert_encoding()
        # refuses a text that is not valid, also one already in UTF-8)
        try {
            return AbstractConnection::remaskSafeUrlText(convert_encoding(url, "UTF-8"));
        } catch (hash<ExceptionInfo> ex) {
            return SafeUrlMask;
        }
    }

    #! Masks a safe URL in UTF-8 again by the rules of @ref connectionprovider_safe_urls (see remaskSafeUrl())
    private:internal static string remaskSafeUrlText(string url) {
        # a safe URL without a scheme starts with "://" (see buildSafeUrl()), which parse_url() refuses: it is parsed
        # with a scheme that is then left out
        bool no_scheme = url.equalPartial("://");
        string text = no_scheme ? "x" + url : url;
        *hash<auto> urlh = Qore::parseURL(text);
        if (!urlh) {
            # user information without a host, which the rules give after the user information of such a URL that
            # parse_url() accepts, as "gen://u:<masked>@:1/p": parsed with a host that is then left out
            *list<*string> m = text =~ x/^([^\/]*:\/\/[^\/?#]*@)([:\/?#].*)?$/s;
            if (m) {
                urlh = Qore::parseURL(m[0] + "x" + m[1]);
                if (urlh) {
                    remove urlh.host;
                    # a path of "/" is not given: the URL had one or another part after the host
                    if (!exists urlh.path) {
                        urlh.path = "/";
                    }
                }
            }
            if (!urlh) {
                return SafeUrlMask;
            }
        }
        if (no_scheme) {
            remove urlh.protocol;
        }
        return AbstractConnection::buildSafeUrl(urlh, text);
    }

    #! Returns the parsed URL hash of the connection without credentials, for the information of the connection
    /** @param urlh the parsed URL hash of the connection

        @return \a urlh without its password and with the values of sensitive parameters masked by the rules of
        @ref connectionprovider_safe_urls, as in the safe URL; an empty hash for a URL that
        @ref Qore::parse_url() "parse_url()" refuses
    */
    private:internal hash<auto> getSafeUrlHash(*hash<auto> urlh) {
        if (!urlh || !AbstractConnection::isUrlParsed(self.url)) {
            return {};
        }
        # the parts of a URL of which get_masked_url() hides more than the password are not given, as the safe URL is
        # not made of them then (see getSafeUrl(hash); qore#9640)
        if (AbstractConnection::maskedTextRuleApplies(self.url, urlh,
                string sub () { return AbstractConnection::buildSafeUrl(urlh, self.url); })) {
            return {};
        }
        LogUrlNameChecker work();
        hash<auto> rv = AbstractConnection::getSafeUrlParts(urlh, work, self.url);
%ifdef QoreDebug
        AbstractConnection::addSafeUrlWork(work);
%endif
        return rv;
    }

%ifdef QoreDebug
    #! Adds to the count of the work of making safe URLs (see dbgTakeSafeUrlWork())
    private:internal static addSafeUrlWork(LogUrlNameChecker work) {
        AutoLock al(dbg_redaction_ops_lock);
        dbg_safe_url_work += work.getUnits();
        if (work.getChecks() > dbg_safe_url_checks) {
            dbg_safe_url_checks = work.getChecks();
        }
    }

    #! @cond nodoc
    #! Returns the work that the masking of safe URLs and of the URL hashes of the information took since the last
    #! call, and resets the count
    /** A debug build only.  For tests: the count is process-wide; each pass over a text (a search, a split, a
        decoding or a match of a regular expression) counts one unit per byte of the text, and each parameter one
        unit
    */
    static int dbgTakeSafeUrlWork() {
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_safe_url_work;
        dbg_safe_url_work = 0;
        return rv;
    }

    #! Returns the most checks of names by the shared rule that the masking of one URL made since the last call,
    #! and resets the count
    /** A debug build only.  For tests: the count is process-wide; it is at most @ref Logger::LogUrlNameChecker::MaximumNameChecks
    */
    static int dbgTakeSafeUrlNameChecks() {
        AutoLock al(dbg_redaction_ops_lock);
        int rv = dbg_safe_url_checks;
        dbg_safe_url_checks = 0;
        return rv;
    }
    #! @endcond
%endif

    #! Returns @ref True "True" if a part of a parsed URL is a non-empty string
    /** a string part is tested by its size, not by its truth value, as the string \c "0" is @ref False "False"
        (a host \c "0" is a host)
    */
    private:internal static bool hasText(auto v) {
        return v.typeCode() == NT_STRING && v != "";
    }

    #! Returns @ref True "True" if @ref Qore::parse_url() "parse_url()" accepts a URL
    private:internal static bool isUrlParsed(*string url) {
        return exists url && exists Qore::parseURL(url);
    }

    #! Returns the parts of a parsed URL hash with no credentials (qore#9317)
    /** @param urlh a parsed URL hash
        @param work the count of the work done (see dbgTakeSafeUrlWork())
        @param url_text the text of the URL that \a urlh was parsed from, if known: a host that can hold credentials
        (see @ref Qore::get_masked_host() "get_masked_host()") is masked unless the strict reading of this text gives
        the same host, which was then not taken from user information (ex: the host list \c "h1:1,h2:2" of
        <tt>mongodb://h1:1,h2:2/db</tt>; qore#9640)

        @return \a urlh without the \c password key, with the \c username, \c host and \c path keys masked by the
        rules of @ref connectionprovider_safe_urls; the \c host, the \c port and the \c path are masked where another
        reader can take them for a part of a sensitive value
    */
    private:internal static hash<auto> getSafeUrlParts(hash<auto> urlh, LogUrlNameChecker work,
            *string url_text) {
        hash<auto> rv = urlh - "password";
        # a part that is not valid text in its encoding (as one with a raw byte of invalid UTF-8, which parse_url()
        # accepts and the URL of deserialized data can have, while the constructor refuses it) cannot be read by
        # character: nothing of the URL is shown but its separators and a valid protocol (qore#9317)
        foreach string key in ("protocol", "username", "password", "host", "path") {
            if (urlh{key}.typeCode() == NT_STRING && !urlh{key}.isEncodingValid()) {
                return AbstractConnection::maskInvalidUrlParts(urlh);
            }
        }
        # set when the text after the user information or the host can be read as a part of a sensitive value
        bool mask_rest = False;
        if (urlh.username.typeCode() == NT_STRING) {
            rv.username = AbstractConnection::maskAuthorityPart(urlh.username, False, \mask_rest, work, True);
            # parse_url() takes the user information up to the last '@': the value of a ";" parameter of the user name
            # can go on through an '@' into what parse_url() takes for the host, the port and the path
            work.addUnits(urlh.username.size());
            if (urlh.username.find(";") >= 0) {
                mask_rest = True;
            }
        }
        # so can a password with an '@' (the end of the user information for a reader that takes it up to the first
        # '@') or with the delimiters of parameters (';', '&', '='), also of a URL without "//", whose scheme
        # parse_url() takes for the user name (as in "jdbc:h;password=@x")
        if (urlh.password.typeCode() == NT_STRING) {
            work.addUnits(urlh.password.size());
            if (urlh.password =~ /[@;&=]/) {
                mask_rest = True;
            }
        }
        if (mask_rest) {
            # the host, the port and the path can be a part of a sensitive value of the user information
            if (urlh.host.typeCode() == NT_STRING && urlh.host != "") {
                rv.host = SafeUrlMask;
            }
            remove rv.port;
            if (urlh.path.typeCode() == NT_STRING) {
                rv.path = AbstractConnection::maskWholePath(urlh.path);
            }
            return rv;
        }
        # a password or a port without a host before a path with an '@': get_masked_url() and other readers take the
        # user information up to that '@', so the port and the path can be a part of the password
        if ((exists urlh.password || urlh.port) && !AbstractConnection::hasText(urlh.host)
            && urlh.path.typeCode() == NT_STRING
            && urlh.path.find("@") >= 0) {
            work.addUnits(urlh.path.size());
            remove rv.port;
            rv.path = AbstractConnection::maskWholePath(urlh.path);
            return rv;
        }
        if (urlh.host.typeCode() == NT_STRING) {
            # a host that can hold credentials is kept if the strict reading of the URL gives the same host, as
            # get_safe_url() does (qore#9640)
            bool strict_host = AbstractConnection::isStrictReadingHost(url_text, urlh.host, work);
            rv.host = AbstractConnection::maskAuthorityPart(urlh.host, True, \mask_rest, work,
                urlh.port || AbstractConnection::hasText(urlh.path), strict_host);
            # a host with ";" parameters before a path with an '@': a reader that takes the user information up to
            # that '@' reads them as ";" parameters of the user name, whose value can go on through it
            if (!mask_rest && urlh.host.find(";") >= 0 && urlh.path.typeCode() == NT_STRING) {
                work.addUnits(urlh.path.size());
                if (urlh.path.find("@") >= 0) {
                    mask_rest = True;
                }
            }
            if (mask_rest) {
                # the text after a sensitive parameter or a masked section can be read as a part of a sensitive value
                remove rv.port;
                if (urlh.path.typeCode() == NT_STRING) {
                    rv.path = AbstractConnection::maskWholePath(urlh.path);
                }
                return rv;
            }
        }
        if (urlh.path.typeCode() == NT_STRING) {
            rv.path = AbstractConnection::maskUrlPath(urlh.path, work);
        }
        return rv;
    }

    #! Returns a parsed URL hash with all its text masked, for a URL with a part that is not valid text
    /** @param urlh the parsed URL hash

        @return \a urlh without its password and port and with its user name, host and path, if any, as
        \c "<masked>" (the path with its leading separator), and its protocol too if it is not valid text
    */
    private:internal static hash<auto> maskInvalidUrlParts(hash<auto> urlh) {
        hash<auto> rv = urlh - ("password", "port");
        if (urlh.protocol.typeCode() == NT_STRING && !urlh.protocol.isEncodingValid()) {
            rv.protocol = SafeUrlMask;
        }
        foreach string key in ("username", "host") {
            if (urlh{key}.typeCode() == NT_STRING && urlh{key} != "") {
                rv{key} = SafeUrlMask;
            }
        }
        if (urlh.path.typeCode() == NT_STRING && urlh.path != "") {
            # the leading separator, read as a byte, which is the character of any ASCII-compatible encoding
            string lead = force_encoding(urlh.path, "ISO-8859-1").substr(0, 1);
            rv.path = (lead == "/" || lead == "?" || lead == "#" ? lead : "") + SafeUrlMask;
        }
        return rv;
    }

    #! Returns a path that is masked as a whole, with its leading separator
    /** @param path the \c path of a parsed URL hash, which holds the path, any query and any fragment

        @return \a path if it has nothing after its leading \c "/", \c "?" or \c "#", otherwise its leading
        separator, if any, and \c "<masked>"
    */
    private:internal static string maskWholePath(string path) {
        string lead = path.substr(0, 1);
        if (lead != "/" && lead != "?" && lead != "#") {
            lead = "";
        }
        return path.size() <= lead.size() ? path : lead + SafeUrlMask;
    }

    #! Masks the user name or the host of a parsed URL hash
    /** @param str the user name or the host
        @param host @ref True "True" for a host, which is masked as a whole also if it has a character that no URL
        syntax has in a host, such as the \c "{...}" options of a datasource
        @param mask_rest set to @ref True "True" if the text after \a str can be read as a part of a sensitive value
        @param work the count of the work done (see dbgTakeSafeUrlWork())
        @param followed @ref True "True" for a user name, which a host follows, and for a host that a port or a path
        follows
        @param strict_host @ref True "True" if \a str is a host that the strict reading of the URL gives too, so
        that it was not taken from user information: it is then not masked only because it can hold credentials

        @return \a str with the parameter section after its first \c ";" masked as in a path, or \c "<masked>" if
        \a str is of another syntax, whose credentials cannot be found
    */
    private:internal static string maskAuthorityPart(string str, bool host, reference<bool> mask_rest,
            LogUrlNameChecker work, bool followed = False, bool strict_host = False) {
        work.addUnits(str.size() * 4);
        int pos = str.find(";");
        string head = pos < 0 ? str : str.substr(0, pos);
        # a sensitive name without a value at the end of the decoded text before the first ';' is followed by the ";"
        # parameters, the password or the host after a user name, or the port, the path, the query or the fragment
        # after a host, which can be read as its value (as "u%3Fpwd@h?p" or "h%3Fpwd?p"); as in path segments, only
        # after a parameter separator of the decoded text
        bool at_end = pos >= 0 || followed;
        # text that is not valid, a '&' anywhere (a separator of parameters for other readers) or a '=' before the
        # first ';' (a parameter of another syntax) make another syntax; so do, in a host, the characters that no URL
        # syntax has in a host; and an encoded ";name=value" with a sensitive name or encoded user information
        if (!str.isEncodingValid()
            || str.find("&") >= 0
            || head.find("=") >= 0
            || (host && str =~ /[{}|\\^"<>`[:space:]]/)
            # a host that can hold credentials, which the compatibility reading of a URL can take from its user
            # information (see get_masked_host()), unless the strict reading of the URL gives the same host (qore#9640)
            || (host && !strict_host && get_masked_host(str) == "<masked>")
            || (head.find("%") >= 0 && work.hasEncodedSensitiveParam(head, at_end, True))
            || (!host && str.find("%") >= 0 && AbstractConnection::hasEncodedColon(str, work))) {
            mask_rest = True;
            return SafeUrlMask;
        }
        if (pos < 0) {
            return str;
        }
        return str.substr(0, pos + 1) + AbstractConnection::maskParams(str.substr(pos + 1), ";", \mask_rest, work);
    }

    #! Returns @ref True "True" if a host that can hold credentials is the host of the strict reading of a URL
    /** @param url_text the text of the URL; @ref False "False" is returned without it
        @param host the host that a reading of \a url_text gave
        @param work the count of the work done (see dbgTakeSafeUrlWork())

        @return @ref True "True" if \a host can hold credentials (see @ref Qore::get_masked_host() "get_masked_host()")
        and @ref Qore::parse_url() "parse_url()" with @ref Qore::QURL_MODE_STRICT accepts \a url_text and gives the
        same host, which was then not taken from user information (qore#9640)
    */
    private:internal static bool isStrictReadingHost(*string url_text, auto host, LogUrlNameChecker work) {
        if (!exists url_text || host.typeCode() != NT_STRING || get_masked_host(host) != "<masked>") {
            return False;
        }
        work.addUnits(url_text.size());
        try {
            return parse_url(url_text, QURL_MODE_STRICT).host === host;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            return False;
        }
    }

    #! Returns @ref True "True" if a user name has a \c ":" once percent-decoded, or cannot be decoded
    /** A reader that decodes the user information before it splits it reads the text after the \c ":" as the
        password
    */
    private:internal static bool hasEncodedColon(string str, LogUrlNameChecker work) {
        work.addUnits(str.size() * 2);
        try {
            string decoded = decode_url(str);
            return !decoded.isEncodingValid() || decoded.find(":") >= 0;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            return True;
        }
    }

    #! Masks the path of a parsed URL hash, which holds the path, any query and any fragment
    /** @param path the \c path of a parsed URL hash
        @param work the count of the work done (see dbgTakeSafeUrlWork())

        @return the path with sensitive values masked by the rules of @ref connectionprovider_safe_urls
    */
    private:internal static string maskUrlPath(string path, LogUrlNameChecker work) {
        if (path == "") {
            return path;
        }
        work.addUnits(path.size() * 8);
        # a ':' before an '@' can be user information that another reader takes from the path, as Qore 2 did, also
        # when the '@' is in the query or the fragment (the password is then the text from the ':' to the '@'); a '{'
        # or a '}', which no URL syntax has, starts text of another syntax, such as the "{...}" options of a
        # datasource: only the segments before the segment with the first of them are given, if no '?', '#' or ';'
        # comes before it
        int cut = -1;
        int colon = path.find(":");
        if (colon >= 0 && path.find("@", colon + 1) > colon) {
            cut = colon;
        }
        foreach string c in ("{", "}") {
            int pos = path.find(c);
            if (pos >= 0 && (cut < 0 || pos < cut)) {
                cut = pos;
            }
        }
        # the segments of the path before its first ';', '?' or '#' are not parameters, but a sensitive name before a
        # '=' in them, as text or once decoded, is a sensitive parameter for another reader (as in "/x;token=t" read
        # as "/token=t" or in "/token%3Dt"): from the first '=' or '%' of the segments, all is masked
        int end = path.size();
        foreach string c in (";", "?", "#") {
            int pos = path.find(c);
            if (pos >= 0 && pos < end) {
                end = pos;
            }
        }
        string segments = path.substr(0, end);
        int found = work.findSensitiveSegmentText(segments, end < path.size());
        if (found >= 0 && (cut < 0 || found < cut)) {
            cut = found;
        }
        if (cut >= 0) {
            foreach string c in ("?", "#", ";") {
                int pos = path.find(c);
                if (pos >= 0 && pos < cut) {
                    cut = pos;
                }
            }
            int slash = cut > 0 ? path.rfind("/", cut - 1) : -1;
            return (slash >= 0 ? path.substr(0, slash + 1) : "") + SafeUrlMask;
        }
        *string frag;
        int pos = path.find("#");
        if (pos >= 0) {
            frag = path.substr(pos + 1);
            path = path.substr(0, pos);
        }
        *string query;
        pos = path.find("?");
        if (pos >= 0) {
            query = path.substr(pos + 1);
            path = path.substr(0, pos);
        }
        # set when the text after a section can be read as a part of a sensitive value: after a section that is masked
        # as a whole or that ends with a sensitive parameter
        bool mask_rest = False;
        pos = path.find(";");
        if (pos >= 0) {
            path = path.substr(0, pos + 1) + AbstractConnection::maskParams(path.substr(pos + 1), ";", \mask_rest,
                work);
        }
        if (exists query) {
            path += "?" + ((mask_rest && query != "")
                ? SafeUrlMask
                : AbstractConnection::maskParams(query, "&", \mask_rest, work));
        }
        if (exists frag) {
            path += "#" + ((mask_rest && frag != "")
                ? SafeUrlMask
                : AbstractConnection::maskParams(frag, "&", \mask_rest, work));
        }
        return path;
    }

    #! Masks a section of parameters: a query, a fragment, or the \c ";" parameters of a path, a user name or a host
    /** @param section the text of the section, without its leading \c "?", \c "#" or \c ";"
        @param sep the separator of its parameters: \c "&" for a query or a fragment, \c ";" for \c ";" parameters
        @param mask_rest set to @ref True "True" if the text after the section can be read as a part of a sensitive
        value: when the section is masked as a whole or ends with a sensitive parameter
        @param work the count of the work done (see dbgTakeSafeUrlWork())

        @return the section with the values of sensitive parameters masked, or \c "<masked>" if the section cannot
        be split unambiguously (see @ref connectionprovider_safe_urls)
    */
    private:internal static string maskParams(string section, string sep, reference<bool> mask_rest,
            LogUrlNameChecker work) {
        if (section == "") {
            return section;
        }
        *list<string> items = AbstractConnection::maskParamItems(section, sep, \mask_rest, work);
        if (!items) {
            mask_rest = True;
            return SafeUrlMask;
        }
        return join(sep, items);
    }

    #! Returns the parameters of a section with the values of sensitive parameters masked
    /** @param section the text of the section, without its leading \c "?", \c "#" or \c ";"
        @param sep the separator of its parameters
        @param mask_rest set to @ref True "True" if the section has a sensitive parameter: the text after its value
        can be read as a part of it
        @param work the count of the work done (see dbgTakeSafeUrlWork())

        @return the parameters of the section with the value of the first sensitive parameter and all that follows it
        masked, or @ref nothing if the section cannot be split unambiguously
    */
    private:internal static *list<string> maskParamItems(string section, string sep, reference<bool> mask_rest,
            LogUrlNameChecker work) {
        work.addUnits(section.size() * 7);
        # a NUL character, which no URL has but the parseUrl() of a subclass can give, makes text that the names and
        # texts checked below cannot be keys of (as a hash key cannot have it): such a section is masked whole
        if (section.find(chr(0)) >= 0) {
            return;
        }
        # characters that the parsers of other URL syntaxes read differently: a '#' (a fragment in a fragment), a '?'
        # (a query in a value), a ';' in a query or a fragment and a '&' in ";" parameters (separators of other
        # parsers), a '/' in ";" parameters (where the value of JDBC-style parameters goes on), a ':' before an '@'
        # (user information)
        if (section.find("#") >= 0
            || section.find("?") >= 0
            || (sep == "&" && section.find(";") >= 0)
            || (sep == ";" && (section.find("/") >= 0 || section.find("&") >= 0))) {
            return;
        }
        int colon = section.find(":");
        if (colon >= 0 && section.find("@", colon + 1) > colon) {
            return;
        }
        list<string> items = split(sep, section);
        # split() leaves out an empty string after a trailing separator
        if (section.substr(-1) == sep) {
            push items, "";
        }
        list<string> rv = ();
        foreach string item in (items) {
            work.addUnits(1);
            if (item == "") {
                push rv, item;
                continue;
            }
            int eq = item.find("=");
            string name = eq < 0 ? item : item.substr(0, eq);
            bool sensitive;
            # a name must have only the characters that every reader reads alike: no '%' or '+', which can be decoded
            # to another name
            if (!name.isEncodingValid() || name !~ /^[A-Za-z0-9._~$!'()*,\[\]-]+$/) {
                if (eq >= 0) {
                    return;
                }
                # a parameter without a value whose decoded text has a sensitive parameter (an encoded "name=value")
                LogEncodedItem encoded = LogEncodedItem::Shown;
                if (item.find("%") >= 0) {
                    encoded = work.checkEncodedItem(item);
                    if (encoded == LogEncodedItem::Value) {
                        return;
                    }
                }
                # a parameter without a value whose name is sensitive as text or once it is percent-decoded (as
                # "pass%77ord"), up to LogUrlNameChecker::MaximumDecodings times, or whose decoded text ends in such a name (as
                # "x%26state"), is a sensitive parameter without a value, as the same name without encoding is: the
                # text after it can be read as its value (qore#9317)
                sensitive = work.isSensitiveName(item)
                    || encoded == LogEncodedItem::Name;
                if (!sensitive) {
                    push rv, item;
                    continue;
                }
            } else {
                sensitive = work.isSensitiveName(name);
            }
            *string value;
            if (eq >= 0) {
                value = item.substr(eq + 1);
                # a further '=' can be read as a part of the name or of the value, except in the padding of base64
                # text: one or two '=' at the end of a value of base64 characters
                if (value.find("=") >= 0 && value !~ /^[A-Za-z0-9+\/_-]*={1,2}$/) {
                    return;
                }
                # a sensitive name before a '=' in the value, as text or once decoded, is a sensitive parameter for
                # another reader; so is one without a value at the end of a path in the value (as "/reset/password"),
                # as it is in the decoded text of an encoded value
                if (!sensitive) {
                    sensitive = (value.find("=") >= 0
                            && work.hasSensitiveParamName(value))
                        || (value.find("/") >= 0
                            && work.hasValuelessSensitiveName(value, True))
                        || (value.find("%") >= 0
                            && work.hasEncodedSensitiveParam(value, True));
                }
            }
            if (sensitive) {
                # the value of the first sensitive parameter is masked with all that follows it, as the text after it
                # can be read as a part of the value
                mask_rest = True;
                push rv, (exists value && value != "") ? name + "=" + SafeUrlMask : item;
                if ($# < items.size() - 1) {
                    push rv, SafeUrlMask;
                }
                return rv;
            }
            push rv, item;
        }
        return rv;
    }

    #! performs options validation in the constructor
    /** @param options a hash with options from the constructor
        @param check_required check that all required options are set

        @return validated option hash

        This method can be overloaded in connections where are options created dynamically for example

        A \c sensitive_headers option (such as the one of @ref HttpConnection, which the connections that take its
        options have too) is checked here: a name that is not a non-empty string or that contains a control
        character is rejected when the connection is created, as the clients and connection managers of the
        connection would reject it, and as the names are used to redact header options in connection information

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option
    */
    private hash<auto> validateOptions(hash<auto> options, bool check_required = True) {
        hash<auto> rv = ConnectionSchemeCache::validateConnectionOptions(name, getConnectionSchemeInfo(), options,
            check_required);
        if (exists rv.sensitive_headers) {
            try {
                HttpClientIo::HttpClientConnectionManager::checkSensitiveHeaderNames(rv.sensitive_headers);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "SENSITIVE-HEADER-ERROR") {
                    rethrow;
                }
                throw "CONNECTION-OPTION-ERROR", sprintf("connection %y: invalid \"sensitive_headers\" option: %s",
                    name, ex.desc);
            }
        }
        AbstractConnection::checkCaTrustOptions(name, rv);
        return rv;
    }

    #! Checks the CA certificate data of a connection when it is created (qore#8969)
    /** An \c ssl_ca_cert_data option is parsed now, so that data that holds no CA certificate is refused when the
        connection is created, not at its first TLS handshake; the data is in the options, so no file is read.  The
        option cannot be combined with a non-empty \c ssl_ca_path or \c ssl_trust_store option, which would be replaced
        by it, as a trust store replaces the CA locations (\c ssl_ca_file can be combined, and gives its certificates
        too).

        @param conn_name the name of the connection
        @param options the validated options

        @throw CONNECTION-OPTION-ERROR the data holds a private key, no certificate or a malformed certificate, or
        is larger than 8 MiB, or the option is combined with a non-empty \c ssl_ca_path or \c ssl_trust_store
        option; the exception names the options but not their content
    */
    private:internal static checkCaTrustOptions(string conn_name, hash<auto> options) {
        try {
            if (!HttpClientIo::http_client_check_ca_cert_data(options.ssl_ca_cert_data, "CONNECTION-OPTION-ERROR")) {
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            throw "CONNECTION-OPTION-ERROR", sprintf("connection %s: %s",
                DataProvider::AbstractDataProvider::getErrorName(conn_name), ex.desc);
        }
        foreach string other in (("ssl_ca_path", "ssl_trust_store")) {
            if (exists options{other} && options{other} !== "") {
                throw "CONNECTION-OPTION-ERROR", sprintf("connection %s: the \"ssl_ca_cert_data\" option cannot be "
                    "combined with the %y option, which it would replace; use \"ssl_ca_file\" and "
                    "\"ssl_ca_cert_data\" to give several CA certificate sources",
                    DataProvider::AbstractDataProvider::getErrorName(conn_name), other);
            }
        }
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
        # a borrower of the connection changes its public members only with data (qore#9701)
        SandboxManager::restrictBorrowedMemberChanges(self);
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
            # a URL that parse_url() refuses is not given in any form, as the credentials in it cannot be found
            # reliably (qore#8959)
            throw "CONNECTION-URL-ERROR", sprintf("Connection url %y is invalid, because it contains control "
                "characters", mask_diagnostic_url(url));
        }
        urlh = parseUrl(self.url);
        # cleared by the base getSafeUrl(hash): a connection whose safe URL a reimplementation makes without it has its
        # own URL syntax (qore#9317)
        own_safe_url = True;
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

        *hash<auto> given = getHash(config, "opts");
        opts = validateOptions(given ?? {});
        orig_opts = opts;
        # the options in which environment variables were replaced, as they were written
        foreach hash<auto> i in (given.pairIterator()) {
            if (i.value.typeCode() == NT_STRING && i.value.find("$") != -1 && opts{i.key}.typeCode() == NT_STRING
                && opts{i.key} !== i.value) {
                given_opts{i.key} = i.value;
                used_opts{i.key} = opts{i.key};
            }
        }

        if (opts.disable_automatic_pings) {
            disable_automatic_pings = True;
        }

        setChildCapabilities();
        setRealUrl(url);
        # the proof of the code that creates the connection, bound to the URL that its clients use (its real URL: the
        # HTTP URL of an HTTP-based connection, whatever its scheme), its proxy (qore#7262) and its CA locations, which
        # its clients give their connection managers (qore#9124)
        creator_proof = HttpClientIo::HttpClientCreatorProof::tryGet(real_url ?? url,
            AbstractConnection::getCreatorProofOptions(opts));
        # the target that restricted code that is lent the connection is confined to (qore#7327)
        creator_target = getLentTarget();
    }

    #! Returns the options that the creator proof of a connection is bound to
    /** @param opts the options of the connection

        @return the \c proxy option, and the \c ssl_ca_file and \c ssl_ca_path options if they are non-empty
        strings: the CA locations that the clients of the connection give their connection managers (qore#9124)
    */
    private:internal static hash<auto> getCreatorProofOptions(*hash<auto> opts) {
        # "auto!": a literal hash would otherwise be narrowed to the type of its value
        hash<auto!> rv = {"proxy": opts.proxy};
        foreach string opt in (("ssl_ca_file", "ssl_ca_path")) {
            if (opts{opt}.typeCode() == NT_STRING && opts{opt} !== "") {
                rv{opt} = opts{opt};
            }
        }
        return rv;
    }

    #! Returns the trust store of the CA trust options of a connection or of a protocol client
    /** The CA trust options give the CA certificates that verify the server of a TLS connection:
        - \c ssl_ca_file: a location of a file of CA certificates in PEM format, read with the
          \c FileLocationHandler module (a bare path or any registered scheme), as the \c ssl_cert_path option is
        - \c ssl_ca_cert_data: CA certificates in PEM format (string) or one in DER format (binary)

        An empty value (ex: an empty form field) counts as not set.  If both options are set, the trust store has the
        certificates of both.  The result is the only trust of the client that it is given to: it does not add to the
        CA certificates of the system, and it does not change the verification of the host name or the verification
        mode (a client that gives the trust store to a socket sets the verification mode of its \c ssl_verify_cert
        option, see @ref Qore::Socket::setSslTrustStore() "Socket::setSslTrustStore()").  The in-memory store is
        shared by every object made from the same set of certificates.

        This is the one processing of the options for every connection scheme and client that takes them (see
        @ref HttpClientIo::http_client_ca_trust_store() "http_client_ca_trust_store()"), so that they all give the
        same results and errors.  An error names the option, but neither a location nor any content, as a file given
        by mistake can hold a secret.

        @param opts the options of the connection or client; only \c ssl_ca_file and \c ssl_ca_cert_data are used
        @param err the error code of an invalid option or content (a location that cannot be read raises the error
        of the read, with a description that names the option)

        @return the trust store, or @ref nothing if neither option has a value

        @throw err an option is not a string (\c ssl_ca_file) or a string or binary (\c ssl_ca_cert_data); a file or
        data holds a private key, no certificate in PEM format (or, for binary data, in DER format), a malformed
        certificate, or is larger than 8 MiB
        @throw FILE-OPEN2-ERROR (or another error of the read) the location of \c ssl_ca_file cannot be read
        @throw PERMISSION-DENIED the calling code may not read the location (a sandbox restriction of the calling code)

        @since ConnectionProvider 3.5
    */
    static *SSLTrustStore getCaTrustStore(*hash<auto> opts, string err = "CONNECTION-OPTION-ERROR") {
        return HttpClientIo::http_client_ca_trust_store(opts, err);
    }

    #! Returns @ref True if the options give CA certificates with a non-empty \c ssl_ca_file or \c ssl_ca_cert_data
    /** @param opts the options of the connection or client

        @return @ref True if \c ssl_ca_file is a non-empty string or \c ssl_ca_cert_data a non-empty string or binary

        @since ConnectionProvider 3.5
    */
    static bool hasCaTrustOptions(*hash<auto> opts) {
        return HttpClientIo::http_client_has_ca_trust_options(opts);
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

        A handler that needs a client gets it with @ref getAsync() or @ref get(), which read the CA certificates that
        the options of the connection name for code that a sandbox governs; they are not read before this method is
        called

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

    #! Refuses code restricted from a functional domain that this module's code would use for it (qore#6954)
    /** The ConnectionProvider module declares the functional domains of its own code, among them \c NETWORK and
        \c FILESYSTEM, which it uses to create the clients of its connection classes (the @ref Qore::FtpClient
        "FtpClient" of an @ref FtpConnection, the @ref Qore::HTTPClient "HTTPClient" of an @ref HttpConnection and the
        @ref Qore::Dir "Dir" of a @ref FilesystemConnection, see getModuleClientDomains()) and to start the poll
        operations of HTTP-based connections; its code does so only for code that may use the domain itself:
        - code restricted from the domain cannot create such a connection (see checkCreation())
        - in a method of a connection that unrestricted code created and lent to it, the domain is lent (see
          @ref sandbox_lent_objects), so it gets the connection's clients with the target that the connection's
          creator gave it
        - any other connection that it reaches (one that module code created in its initialization, for example, one
          that restricted code created, also a copy of a lent connection, or one that library code holds or uses for
          it) gives it no client, async client, data provider, ping or poll operation, also through library code:
          \c PERMISSION-DENIED; library code that acts for it lends nothing, also with a connection that the host lent
          it and that it gives the library code (it calls the connection's methods itself and gives what they return)

        The calling code is decided by @ref Qore::SandboxManager::isCallerRestricted()
        "SandboxManager::isCallerRestricted()", so its parse options and the restrictions of a sandbox that governs it
        count.

        @param dom the functional domains (\c DOM_NETWORK, \c DOM_FILESYSTEM) that the module's code uses for the
        operation; 0 for none

        @throw PERMISSION-DENIED the calling code is restricted from a domain in \a dom

        @since %ConnectionProvider 3.1
    */
    final private checkCallerClientDomains(int dom) {
        if (!dom || !SandboxManager::isCallerRestricted(dom)) {
            return;
        }
        int restricted = 0;
        foreach int d in (ConnectionDomains) {
            if ((dom & d) && SandboxManager::isCallerRestricted(d)) {
                restricted |= d;
            }
        }
        throw "PERMISSION-DENIED", sprintf("connection %y: the calling code is restricted from the %s functional "
            "domain and may use only a connection that unrestricted code created and lent to it", name,
            AbstractConnection::getDomainNames(restricted));
    }

    #! Returns the functional domains that this module's code uses to create the connection's clients (qore#6954)
    /** The clients of an @ref FtpConnection and of an @ref HttpConnection use the network, and those of a
        @ref FilesystemConnection the file system, also for a subclass; a connection class of another module creates
        its clients with the code of its own module, which declares its own domains, so 0 is returned for it.  The
        class decides, not a method that a subclass could override.

        @since %ConnectionProvider 3.1
    */
    final private:internal int getModuleClientDomains() {
        if (self instanceof FilesystemConnection) {
            return DOM_FILESYSTEM;
        }
        if (self instanceof FtpConnection || self instanceof HttpConnection) {
            return DOM_NETWORK;
        }
        return 0;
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
        redaction_cache_lock = new Mutex();
        creator_restrictions = AbstractConnection::getCreatorRestrictions();
        creator_lent_restrictions = AbstractConnection::getCreatorLentRestrictions();
        # the deserializing code is the creator of the connection, also of the classes that its options name
        creator_may_load_classes = AbstractConnection::getCreatorMayLoadClasses();
        creator_proof = HttpClientIo::HttpClientCreatorProof::tryGet(members.real_url ?? members.url,
            AbstractConnection::getCreatorProofOptions(members.opts));
        creator_program_id = SandboxManager::getCallerProgramId();
        creator_may_receive = SandboxManager::callerMayReceiveHostSecrets();
        checkCreation(members.name);
        # as in constructorInit() (qore#9701)
        SandboxManager::restrictBorrowedMemberChanges(self);
        # the transient and internal members are the deserializing process's own, never the serialized data's
        self += members - TransientMembers;
        # the target of the deserialized connection, which the deserializing code creates (qore#7327)
        creator_target = getLentTarget();
        # the parsed URL is made again from the URL, as when the connection is created, so that the url_hash of the
        # information agrees with the URL and not with the serialized data (it is empty if the URL cannot be parsed
        # again); whether the connection has a URL syntax of its own is found as when it is created (see
        # constructorInit()), and such a connection makes its safe URL again with its getSafeUrl(hash); for another
        # one, the safe URL that the rules make of the URL is the most that is shown: a serialized safe URL is kept if
        # it is that one with parts of it masked (as module-v8's TypeScriptAppRestConnection masks a secret path
        # segment after the connection is created), else it is masked again by the rules and kept if that gives such a
        # form, as for one serialized before the rules, else nothing of the URL is shown; the safe URL of data
        # serialized before the rules is masked so no less than the safe URL of a new connection (qore#9317)
        *string stored_safe_url = members.safe_url.typeCode() == NT_STRING ? members.safe_url : NOTHING;
        own_safe_url = False;
        *string shown;
        bool parsed = False;
        # data without a URL (a subclass that gives its URL itself after deserialization, qore#6385) has no parsed URL
        # and shows nothing of a URL
        if (!exists self.url) {
            urlh = {};
        } else {
            try {
                urlh = parseUrl(self.url);
                parsed = True;
                own_safe_url = True;
                shown = getSafeUrl(urlh);
            } catch (hash<ExceptionInfo> ex) {
                own_safe_url = False;
                remove shown;
                if (!parsed) {
                    # nothing of the serialized parsed URL is shown
                    urlh = {};
                }
            }
        }
        if (own_safe_url) {
            safe_url = shown;
        } else {
            if (!exists shown) {
                # the base rules on the URL; serialized data can have no URL, whose parsing fails above, and then
                # nothing is shown (qore#9317)
                *hash<auto> h = exists self.url ? Qore::parseURL(self.url) : NOTHING;
                shown = h ? AbstractConnection::buildSafeUrl(h, self.url) : SafeUrlMask;
            }
            if (exists stored_safe_url && AbstractConnection::isMaskedFormOf(stored_safe_url, shown)) {
                safe_url = stored_safe_url;
            } else {
                string remasked = AbstractConnection::remaskSafeUrl(stored_safe_url);
                safe_url = AbstractConnection::isMaskedFormOf(remasked, shown) ? remasked : SafeUrlMask;
            }
        }
        # issue #7236: a connection that was never checked is not up; a connection serialized before
        # ConnectionProvider 3.1 has up True with the status "not checked"
        if (status == "not checked") {
            up = False;
        }
    }

    #! The members that deserializeMembers() assigns itself
    const TransientMembers = ("transient_info", "sandbox_check", "state_lock", "creator_restrictions",
        "creator_proof", "creator_program_id", "creator_target", "creator_may_load_classes",
        "creator_lent_restrictions", "own_safe_url", "creator_may_receive");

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

} # ConnectionProvider namespace
