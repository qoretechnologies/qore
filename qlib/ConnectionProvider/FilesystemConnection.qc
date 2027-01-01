# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore FilesystemConnection class definition

/*  FilesystemConnection.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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
#! class for filesystem connections; returns an object of type @ref Qore::Dir
/** this can be used to monitor filesystem free space or to ensure a network filesystem is mounted, for example

    supports the following option:
    - \c "readonly": does not mark the connection as down if the directory is read-only, and makes the data
      providers that the connection returns read-only; use for example if the connection should point to a
      read-only base directory; interface directories should normally be writable

    The connection defines the location and the access of its data providers: the
    @ref FileDataProvider::FileDataProvider "FileDataProvider" that getDataProvider() returns has the connection's
    directory as its root and is locked to it, and it is read-only if the connection is read-only; constructor
    options that the caller gives cannot change them (a caller may make the data provider of a writable connection
    read-only with the \c "readonly" constructor option)

    The \c "filepoller" data provider subtype polls the connection's directory: a \c "path" constructor option is
    accepted only if it is an absolute path that names that directory after normalization (symbolic links and
    environment variables in it are not resolved), and any other value raises \c DATA-PROVIDER-ERROR; a caller that
    needs to poll another directory uses a connection to that directory

    Code restricted from external information (see
    @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), such as
    code that the connection is lent to, is not given the connection's directory, which is a host directory: for it,
    the connection's directory is the root directory: getUrl(), getSafeUrl(), getInfo(), getInfoAsData(),
    getExtendedInfo(), getExtendedInfoAsData(), getConfigHash(), ping(), startPollConnect() and startPollRequest()
    give the URL as <tt>file://</tt> (with the connection's scheme) and the \c path of the \c url_hash as
    <tt>"/"</tt>, and the \c CONNECTION-ERROR of get() does not name the directory; the data provider of the
    connection gives it the paths of its responses relative to the connection's directory, and errors without it (see
    its documentation).  The \c url, \c safe_url, \c real_url and \c urlh members are public, and reading them is not
    restricted (<a href="https://github.com/qoretechnologies/qore/issues/7945">issue 7945</a>); neither is the
    location of getFileLocationRedirect(), which the file location handlers use to reach the file, and the path of
    the @ref Qore::Dir "Dir" that get() returns (qore#7954).  As such code is given <tt>file://</tt> as the URL, a
    connection that is made from what it is given (getUrl(), getConfigHash()) has the root directory of the file
    system as its directory, not the connection's; code that makes connections for it uses the connection itself.

    @note the path is subject to environment variable substitution via @ref Util::substitute_env_vars()
    (\c $VAR, \c ${VAR}, <tt>\$(VAR)</tt>); an undefined variable becomes an empty string, and \c $ has no escape
    syntax.  Since %ConnectionProvider 3.41, the connection keeps the text of the path (also in getInfo()
    and in its members), and the references are replaced each time that the directory is used.  Code that gets no
    environment variables (see @ref Util::env_vars_allowed() "env_vars_allowed()") and that such a connection is lent
    to can use its \c FileDataProvider and ping() if the host permitted it with allowEnvReferences(); get(), file
    locations in the connection and the \c "filepoller" subtype, whose results name the directory, are refused to it
    with \c ENV-SUBSTITUTION-ERROR

    @note a path that is not absolute after the substitution is taken from the root directory, not from the current
    directory: <tt>dir://reports</tt> is the directory \c /reports, the same as <tt>dir:///reports</tt>
*/
public class FilesystemConnection inherits AbstractConnectionWithInfo {
    #! The connection's clients use the file system (qore#6981)
    private final int getConnectionDomainsImpl() {
        return DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const hash<ConnectionSchemeInfo> ConnectionScheme = ConnectionProvider::connection_scheme_presentation("ConnectionProvider",
            "FilesystemConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Filesystem connection",
            "short_desc": "A connection to the local filesystem",
            "desc": "A connection to the local filesystem",
            "cls": Class::forName("FilesystemConnection"),
            "schemes": {
                "file": True,
                "dir": True,
            },
            "options": {
                "readonly": <ConnectionOptionInfo>{
                    "display_name": "Read-only",
                    "short_desc": "Makes the connection and its data providers read-only",
                    "type": "bool",
                    "desc": "Does not mark the connection as down if the filesystem location is read only, and makes "
                        "the data providers that the connection returns read-only: they cannot create, delete, move, "
                        "copy to or make directories in the location; use for example if the connection should point "
                        "to a read-only base directory; interface directories should normally be writable",
                    "default_value": False,
                },
            },
        });

        #! Data provider subtypes supported
        const hash<auto> DataProviderSubtypeMap = {
            "filepoller": {
                "module": "FilePoller",
                "class": "FileDelayedPollerDataProvider",
                "option_class": "FilePollerDataProviderBase",
                "options": "ConstructorOptions",
            },
        };
    }

    private {
        #! Data provider subtype info
        static hash<string, *hash<string, hash<DataProviderOptionInfo>>> subtype_info = {};
    }

    private:internal {
        #! Data provider subtype lock
        static Mutex subtype_lck();
    }

    #! creates the FilesystemConnection object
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
        setupFsOpts();
    }

    #! creates the FilesystemConnection object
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
        setupFsOpts();
    }

    #! returns \c "file"
    string getType() {
        return "file";
    }

    #! Returns the connection URL
    /** @return the connection URL; for code restricted from external information (see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), the
        URL of the root directory with the connection's scheme, as the connection's directory is a host directory
        (qore#7954)
    */
    string getUrl() {
        if (SandboxManager::callerMayReadExternalInfo()) {
            return AbstractConnectionWithInfo::getUrl();
        }
        return getRootUrl();
    }

    #! Returns a @ref ConnectionInfo hash of information about the connection
    /** @param opts connection information options; see AbstractConnection::getInfo()

        @return a @ref ConnectionInfo hash of information about the connection; for code restricted from external
        information (see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), the
        \c url is the URL of the root directory with the connection's scheme and the \c path of the \c url_hash is
        <tt>"/"</tt>, as the connection's directory is a host directory (qore#7954)
    */
    hash<ConnectionInfo> getInfo(*hash<auto> opts) {
        hash<ConnectionInfo> h = AbstractConnectionWithInfo::getInfo(opts);
        if (!SandboxManager::callerMayReadExternalInfo()) {
            h.url = getRootUrl();
            h.url_hash.path = "/";
        }
        return h;
    }

    #! returns a @ref ConfigInfo hash of static configuration information about the connection
    /** @returns a @ref ConfigInfo hash of static configuration information about the connection; for code
        restricted from external information (see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), the
        \c url is the URL of the root directory with the connection's scheme, as the connection's directory is a host
        directory (qore#7954)
    */
    hash<ConfigInfo> getConfigHash() {
        hash<ConfigInfo> h = AbstractConnectionWithInfo::getConfigHash();
        if (!SandboxManager::callerMayReadExternalInfo()) {
            h.url = getRootUrl();
        }
        return h;
    }

    #! returns @ref True
    /** @return @ref True
    */
    bool hasDataProvider() {
        return True;
    }

    #! Returns a data provider object for this connection
    /** @param constructor_options any additional constructor options for the data provider; the \c "root" and
        \c "lock" options are ignored, and the \c "readonly" option is ignored if the connection is read-only

        @return a @ref FileDataProvider::FileDataProvider "FileDataProvider" whose root is the connection's directory,
        which is locked to it, and which is read-only if the connection is read-only (or if \a constructor_options
        sets \c "readonly")

        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the module's code creates the data provider only for code that may use the file system (qore#6954)
        checkCallerClientDomains(DOM_FILESYSTEM);
        # the data provider is created from the connection's members and its constructor options: for restricted code
        # that was lent the connection, from its creator's members, and with options that cannot change the target
        # (qore#7327)
        AbstractConnection src = getLentDataProviderSource(constructor_options);
        *string path = cast<FilesystemConnection>(src).getBoundPath();
        load_module("FileDataProvider");
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        # the connection defines the location and the access of the data provider: its directory is the root that the
        # provider is locked to, and a read-only connection gives a read-only provider; the caller's options cannot
        # change them (qore#7806)
        hash<auto> dp_opts = constructor_options + {
            "root": path ?? "/",
            "lock": True,
        };
        if (src.opts.readonly) {
            dp_opts.readonly = True;
        }
        object dp;
        try {
            dp = create_object("FileDataProvider", dp_opts);
        } catch (hash<ExceptionInfo> ex) {
            throwPathError(ex);
            rethrow;
        }
        # the provider gets the text of the directory, and replaces the references in it
        if (has_env_reference(dp_opts.root) && !dp.hasCallableMethod("setRootExpanded")
            && !SandboxManager::callerMayReceiveHostSecrets()) {
            throw "CONNECTION-VERSION-ERROR", sprintf("connection %y: the version of the FileDataProvider module that "
                "is loaded cannot hide the connection's directory from the calling code", name);
        }
        return dp;
    }

    #! Returns a \c "file" scheme redirect for the given path
    /** @param path the path relative to the connection's directory
        @param write @ref True if the location will be written to

        @return a @ref FileLocationRedirect hash for the \c "file" scheme

        References to environment variables in \a path are replaced for the calling code before the path is checked
        (see @ref Util::substitute_env_vars() "substitute_env_vars()")

        @throw LOCATION-ERROR empty path; path resolves outside the connection's directory, or to a path with a
        reference to an environment variable that the replaced \a path did not have
        @throw CONNECTION-ERROR the connection is read-only and \a write is @ref True
        @throw ENV-SUBSTITUTION-ERROR a reference in \a path cannot be replaced

        @since ConnectionProvider 3.1
    */
    private *hash<FileLocationRedirect> getFileLocationRedirectImpl(string path, bool write) {
        if (write && opts.readonly) {
            throw "CONNECTION-ERROR", sprintf("connection %y is read-only; cannot write to a file location in it",
                name);
        }
        string dir = getDirectory("a file location in it");
        # the path that is checked is the one that is used
        string used = path.find("$") < 0 ? path : substitute_env_vars(path);
        string location;
        try {
            location = AbstractConnection::getConfinedFileLocationPath(name, dir, used);
        } catch (hash<ExceptionInfo> ex) {
            if (used == path) {
                rethrow;
            }
            # the error gives the path as it was written
            throw ex.err, sprintf("connection %y: file location path %y is empty or resolves outside the connection's "
                "base directory", name, path);
        }
        # the handler replaces the references in a location, and a path that has none can get one when its ".." parts
        # are resolved or when it is added to the directory: it would name another file than the one checked here
        if (has_env_reference(location)) {
            throw "LOCATION-ERROR", sprintf("connection %y: file location path %y has a reference to an environment "
                "variable after its \"..\" parts are resolved in the connection's base directory", name, path);
        }
        return <FileLocationRedirect>{
            "scheme": "file",
            "location": location,
        };
    }

    #! Raises \c UNSUPPORTED: file connections do not support the polling API
    /** The error names the connection's URL as getSafeUrl() shows it to the caller (qore#7954)

        @throw UNSUPPORTED file connections do not support the polling API
    */
    Qore::AbstractPollOperation startPollConnect(*Logger::LoggerInterface logger) {
        throw "UNSUPPORTED", sprintf("connection %y (%s) does not support the polling API", name, getShownUrl());
    }

    #! Raises \c UNSUPPORTED: file connections do not support the async request API
    /** The error names the connection's URL as getSafeUrl() shows it to the caller (qore#7954)

        @throw UNSUPPORTED file connections do not support the async request API
    */
    Qore::AbstractPollOperation startPollRequest(string method, string path, auto body, *hash<auto> headers,
            *Logger::LoggerInterface logger) {
        throw "UNSUPPORTED", sprintf("connection %y (%s) does not support the async request API", name,
            getShownUrl());
    }

    #! Returns the safe URL that the connection shows
    /** For code restricted from external information, the URL of the root directory with the connection's scheme
        (qore#7954); see AbstractConnection::getShownUrl()
    */
    private string getShownUrl() {
        if (SandboxManager::callerMayReadExternalInfo()) {
            return AbstractConnectionWithInfo::getShownUrl();
        }
        return getRootUrl();
    }

    #! Returns the URL of the root directory with the connection's scheme, for code restricted from external info
    private:internal string getRootUrl() {
        return getSafeUrl(urlh + {"path": "/"});
    }

    #! Returns connection features
    private *hash<string, bool> getFeaturesImpl() {
        return {
            AbstractConnection::CF_FILE_LOCATIONS: True,
        };
    }

    #! Raises an error of the connection's directory as code that may not know its real path gets it
    /** Returns if the error can be given as it is; see @ref Util::get_expanded_path_error()
        "get_expanded_path_error()"

        @param dir the directory that was used
        @param ex the error
    */
    private:internal throwError(string dir, hash<ExceptionInfo> ex) {
        string written = getWrittenPath(dir);
        if (written != dir && (*hash<auto> e = get_expanded_path_error(written, dir, ex))) {
            throw e.err, e.desc, e.arg;
        }
    }

    #! Normalizes the parsed filesystem URL after deserialization
    /** A reference to an environment variable in the path stays as it is; if the connection was not created with it,
        the use of the connection raises an error (see getBoundPath())
    */
    private:internal deserializeMembers(hash<auto> members) {
        # the first part of a relative path is parsed as the host
        string given = (urlh.host ?? "") + (urlh.path ?? "");
        if (!given.val()) {
            return;
        }
        if (has_env_reference(given)) {
            remove urlh.host;
            urlh.path = getKeptPath(given) ?? given;
            takeLentTargetSnapshot();
            return;
        }
        setupFsOpts();
    }

    #! Returns the connection's directory for an error: as it was written for code that may not know its real path
    private:internal string getShownPath(string dir) {
        return SandboxManager::callerMayReceiveHostSecrets() ? dir : getWrittenPath(dir);
    }

    #! Returns the connection's directory for code that may see it
    /** @param use what the directory is needed for, for the error

        @throw ENV-SUBSTITUTION-ERROR the URL of the connection has a reference to an environment variable, and the
        calling code gets no environment variables: such code uses the connection's data provider, which does not show
        the directory
        @throw CONNECTION-ERROR a reference was written into the path after the connection was created
    */
    private:internal string getDirectory(string use) {
        string dir = getBoundPath() ?? "/";
        if (!isEnvReferencePath(dir)) {
            return dir;
        }
        if (has_env_reference(dir) && !env_vars_allowed()) {
            throw "ENV-SUBSTITUTION-ERROR", sprintf("connection %y: the directory is given with a reference to an "
                "environment variable, and the calling code gets no environment variables, so it cannot get %s; use "
                "the data provider of the connection", name, use);
        }
        return normalize_dir(substitute_env_vars(dir));
    }

    #! Common constructor initialization
    private setupFsOpts() {
        # the URL hash is parsed with parse_url() which will put a string in the
        # "host" key if it does not look like an absolute path, in which case "host"
        # needs to be prepended back to the path
        if (exists urlh.host) {
            urlh.path = (remove urlh.host) + urlh.path;
        }

        if (urlh.path.val() && has_env_reference(urlh.path)) {
            # the connection keeps the text: the reference is replaced when the directory is used; refused here for
            # code that gets no environment variables
            string given = urlh.path;
            string used = substitute_env_vars(given);
            if (!absolute_path(used)) {
%ifdef Windows
                string prefix = "c:\\";
%else
                string prefix = "/";
%endif
                urlh.path = prefix + given;
            }
            # the status after an error, which any code can read, gives the path as it was written
            setGivenPath(given);
            takeLentTargetSnapshot();
            return;
        }

        if (!absolute_path(urlh.path)) {
%ifdef Windows
            # here we have to guess where the "root" is
            urlh.path = "c:\\" + urlh.path;
%else
            urlh.path = "/" + urlh.path;
%endif
        }

        # sanitize / normalize the path
        urlh.path = normalize_dir(urlh.path);
        # the members are normalized after the base class took its snapshot of them (qore#7327)
        takeLentTargetSnapshot();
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

    #! returns a data provider object for connection subtype passed as an argument
    /** @param subtype the subtype of data provider supported, in case the connection can return multiple data
        providers
        @param constructor_options any additional constructor options required by the data provider

        @return a data provider object for the connection and subtype passed as an argument; a subtype with a
        \c "path" option (the \c "filepoller" subtype) has the connection's directory as its path

        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain and was not
        lent the connection (see AbstractConnection::checkCallerClientDomains(); qore#6954)
        @throw DATA-PROVIDER-ERROR the given subtype is not valid; the \c "path" constructor option is not an absolute
        path that names the connection's directory
    */
    private AbstractDataProvider getDataProviderImpl(string subtype, *hash<auto> constructor_options) {
        # the module's code creates the data provider only for code that may use the file system (qore#6954)
        checkCallerClientDomains(DOM_FILESYSTEM);
        *hash<auto> conf = DataProviderSubtypeMap{subtype};
        if (!conf) {
            throw "DATA-PROVIDER-ERROR", sprintf("file connections do not support data provider subtype %y; "
                "supported subtypes: %y", subtype, keys getDataProviderSubtypes());
        }
        if (opts.readonly && subtype =~ /write/i) {
            throw "DATA-PROVIDER-ERROR", sprintf("cannot return a %s data provider for readonly file connections",
                conf."class");
        }
        checkSubtypeInfo();
        constructor_options = {} + constructor_options;
        if (subtype_info{subtype}.path) {
            # the connection's directory is the subtype's path; a caller cannot point it at another directory, and is
            # told so rather than having its path replaced, as the poller hands the files of the directory that it
            # polls to handlers that move or delete them (qore#7806); a relative path is refused, so that the result
            # does not depend on the process's working directory
            string dir = getDirectory(sprintf("a data provider of the type %y", subtype));
            auto path = constructor_options.path;
            if (exists path && path !== ""
                && (path.typeCode() != NT_STRING || !absolute_path(cast<string>(path))
                    || normalize_dir(cast<string>(path)) != dir)) {
                throw "DATA-PROVIDER-ERROR", sprintf("file connection %y: the %y data provider uses the connection's "
                    "directory %y; the \"path\" option %y names another directory; use a connection to that "
                    "directory instead", name, subtype, getShownPath(dir), path);
            }
            constructor_options.path = dir;
        }
        # a subtype with a "readonly" option is read-only unless the caller makes it writable, and always for a
        # read-only connection (qore#7806); no subtype has the option at present (the file poller only reads)
        if (subtype_info{subtype}.readonly && (opts.readonly || !exists constructor_options.readonly)) {
            constructor_options.readonly = True;
        }
        hash<auto> dp_opts = getSubtypeOptions(subtype_info{subtype}, constructor_options);
        try {
            return create_object(conf."class", dp_opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(constructor_options.path ?? "", ex);
            rethrow;
        }
    }

    #! Returns a hash of data provider constructor option info, if applicable
    /** @return a hash of data provider constructor option info for the primary data provider, if applicable
    */
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        load_module("FilePoller");
        Class cls = Class::forName("FilePollerDataProviderBase");
        return {
            "filepoller": cls.getConstant("ConstructorOptions").getValue(),
        };
    }

    #! returns a @ref Qore::Dir object
    /** @param connect if @ref True "True", then the target directory is checked for existence and if it's writable,
        if either check fails, an exception is thrown
        @param rtopts this connection type does not accept any runtime option, so this parameter is ignored

        @return a @ref Qore::Dir object
    */
    private Dir getImpl(bool connect = True, *hash rtopts) {
        return getCheckedDir(urlh.path.val() ? getDirectory("a Dir object") : NOTHING, connect);
    }

    #! Returns the object for the directory
    /** @param path the path of the directory
        @param check if the directory is checked for existence and if it is writable
    */
    private:internal Dir getCheckedDir(*string path, bool check) {
        Dir dir();
        if (path.val()) {
            try {
                dir.chdir(path);
            } catch (hash<ExceptionInfo> ex) {
                throwError(path, ex);
                rethrow;
            }
        }
        if (check) {
            bool usable;
            try {
                usable = opts.readonly || (is_writeable(path) && dir.exists());
            } catch (hash<ExceptionInfo> ex) {
                throwError(path ?? "", ex);
                rethrow;
            }
            if (!usable) {
                # the directory is a host directory: not named to code restricted from external information
                # (qore#7954)
                if (!SandboxManager::callerMayReadExternalInfo()) {
                    throw "CONNECTION-ERROR", sprintf("connection %y (type %y) points to a non-existent, "
                        "inaccessible, or read-only directory", name,
                        get_masked_url_scheme(urlh.protocol));
                }
                throw "CONNECTION-ERROR", sprintf("connection %y (type %y url %y) points to non-existent, "
                    "inaccessible, or read-only directory %y", name, get_masked_url_scheme(urlh.protocol),
                    safe_url, getShownPath(path ?? ""));
            }
        }
        return dir;
    }

    #! Performs the internal ping
    /** Code that gets no environment variables gets no @ref Qore::Dir "Dir" object of a connection whose URL has a
        reference to one: the directory is then only checked, with the permission of the host (see
        @ref AbstractConnection::allowEnvReferences())
    */
    private pingImpl() {
        if (!isEnvReferencePath(getBoundPath()) || env_vars_allowed()) {
            AbstractConnectionWithInfo::pingImpl();
            return;
        }
        FilesystemConnection src = cast<FilesystemConnection>(getLentTargetSource());
        *EnvReferenceGrant env_grant = has_env_permission
            ? grantEnvReferencesInModule(new ConnectionModuleKey())
            : NOTHING;
        EnvReferenceProof::readLocation(src.getBoundPath(), bool sub (string path) {
            src.getCheckedDir(normalize_dir(path), True);
            return True;
        });
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }
}
} # ConnectionProvider namespace
