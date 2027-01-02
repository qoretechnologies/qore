# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerConnection.qc module for returning file data from a named connection and a path

/*  FileLocationHandlerConnection Copyright 2021 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FileLocationHandler module
public namespace FileLocationHandler {
#! The class for handling \c "conn://" and \c "connection://" locations
/** Locations have the form:
    @verbatim
conn://<connection-name>/<path>[{<options>}]
    @endverbatim

    The path is always relative to the connection's own base location; the connection supplies the host,
    the credentials, and the root, and the location string supplies only the leaf.  A leading slash in the path
    does not make it absolute, and \c ".." segments that would escape the connection's base are rejected.

    Connections are resolved through the \c ConnectionProvider module, which is loaded dynamically on first use;
    this module does not declare a dependency on it.

    Resolution proceeds in tiers:
    - the connection returns a \c ConnectionProvider::FileLocationRedirect hash naming an existing scheme, and
      dispatch re-enters that scheme's handler; this covers the local filesystem, FTP, SFTP, and plain HTTP,
      reusing those handlers' blocking, streaming, and polling implementations unchanged; the options of the
      location take precedence over those of the redirect, except for those that the redirect names in its
      \c fixed_opts: a location option with one of these names that sets another value than the connection's raises
      \c LOCATION-ERROR, which does not give the value (an FTP connection fixes \c ssl_verify_cert in this way, and an
      HTTP connection its proxy, client certificate and key, pinned server certificate, TLS verification and response
      body size limit; <a href="https://github.com/qoretechnologies/qore/issues/8744">issue 8744</a>,
      <a href="https://github.com/qoretechnologies/qore/issues/8893">issue 8893</a>,
      <a href="https://github.com/qoretechnologies/qore/issues/8931">issue 8931</a>), and a location option named in
      its \c secret_opts is refused with any value; the location is refused with \c LOCATION-ERROR unless it names
      the host, port and user information that the connection's locations name, so that its path cannot change the
      target of the connection
    - the connection provides a native handler object through
      \c ConnectionProvider::AbstractConnection::getFileLocationHandler()

    A read with a \c method option other than \c GET or \c HEAD is allowed only if the connection may be written
    to, as such a request can change data on the server.

    @note Symbols in the \c ConnectionProvider module are referenced above as plain text rather than with
    <tt>\@ref</tt>: this module deliberately does not depend on \c ConnectionProvider (see the class notes on
    dynamic loading), so its documentation tag file is not available when these docs are generated and the
    references would not resolve

    @note Location strings are frequently derived from user or partner data, and a named connection can reach any
    configured system.  Use
    @ref FileLocationHandler::FileLocationHandler::setConnectionFilter() "FileLocationHandler::setConnectionFilter()"
    or the \c QORE_FILE_LOCATION_CONNECTIONS environment variable to restrict which connections are reachable.

    @since FileLocationHandler 3.0
*/
class FileLocationHandlerConnection inherits AbstractFileLocationHandler {
    public {
        #! Valid connection location options
        /** Options not declared here are passed through to the resolved target and validated against it
        */
        const ConnectionLocationOpts = {
            "container": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the container (bucket, drive, or parent folder) holding the file, for connections that "
                    "require one",
            },
            "conn_rtopts": <FileHandlerOptionInfo>{
                "type": "hash",
                "desc": "runtime options passed to the connection when acquiring it",
                "sensitive_entries_rule": "client-options",
            },
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the encoding of the file's data (read / write)",
            },
            "follow_url": <FileHandlerOptionInfo>{
                "type": "bool",
                "default_value": True,
                "desc": "for connections whose read operation returns a URL rather than data, retrieve the URL "
                    "returned",
            },
            "path_is_id": <FileHandlerOptionInfo>{
                "type": "bool",
                "default_value": False,
                "desc": "the path is an opaque object ID rather than a hierarchical path",
            },
            "subtype": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the data provider subtype to use, for connections providing more than one",
            },
        };

        #! Valid connection location read options
        /** \c encoding_errors is passed through to the resolved target, which gives its default (\c "raise") when
            it is not set

            @since FileLocationHandler 3.0
        */
        const ConnectionLocationReadOpts = ConnectionLocationOpts + {
            "encoding_errors": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": EncodingErrorsOption.desc,
            },
        };

        #! The module providing connection resolution
        const ConnectionProviderModule = "ConnectionProvider";

        #! The path of the redirect that gives the target of a connection's locations (qore#8931)
        /** It has no character that the location parser could take for the end of user information
        */
        const TargetReferencePath = "f";
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the string of the file's contents, if it can be retrieved
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getTextFile(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getBinaryFile(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Retrieves a resource and its metadata from the given location
    /** The resolved target provides the data and metadata; the requested location is the connection location

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private hash<FileResourceResult> getResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        hash<FileResourceResult> rv;
        try {
            rv = r.handler.getResource(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
        # the resolved target location can carry credentials; the connection location is reported instead
        rv.info.requested_location = scheme + "://" + location;
        if (FileLocationHandlerConnection::hidesPath(r)) {
            rv.info.effective_location = NOTHING;
        }
        return rv;
    }

    #! Retrieves a text file and the way that it came from the given location
    /** The resolved target provides the text and the way; the requested location is the connection location

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the text and the way that it came

        @since FileLocationHandler 3.11
    */
    private hash<FileTextResult> getTextResourceImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        hash<FileTextResult> rv;
        try {
            rv = r.handler.getTextResource(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
        # the resolved target location can carry credentials; the connection location is reported instead
        rv.requested_location = scheme + "://" + location;
        return rv;
    }

    #! Retrieves an I/O poller to retrieve a resource and its metadata from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        string requested_location = scheme + "://" + location;
        Qore::AbstractPollOperation poller;
        try {
            poller = r.handler.getResourcePoller(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
        # decided for the code that makes the operation, as another thread can continue it
        bool hide = FileLocationHandlerConnection::hidesPath(r);
        return new FileResourcePollOperation(poller,
            hash<FileResourceResult> sub (auto output) {
                hash<FileResourceResult> rv = output;
                rv.info.requested_location = requested_location;
                if (hide) {
                    rv.info.effective_location = NOTHING;
                }
                return rv;
            });
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data
    */
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getIoPollerForLocation(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Returns a stream reader for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getStreamReader(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getBinaryStream(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Returns @ref True if the data at the given location can be read only once
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the answer of the handler of the location that the connection gives

        @since %FileLocationHandler 3.27
    */
    private bool isReadOnceImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, False);
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.isReadOnce(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, True);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            r.handler.writeFile(r.scheme, r.location, contents, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        hash<ResolvedLocation> r = resolve(scheme, location, opts, True);
        # the connection allows the location that it resolves to, with the options that it gives (qore#6959)
        FileLocationCallerExemption exemption(r.handler, r.scheme, r.handler.getCallerDomains(r.scheme, r.conn_opts));
        try {
            return r.handler.getOutputStream(r.scheme, r.location, r.opts);
        } catch (hash<ExceptionInfo> ex) {
            throwError(scheme, location, r, ex);
            rethrow;
        }
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return ConnectionLocationReadOpts;
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return ConnectionLocationOpts;
    }

    #! Returns @ref True; options are validated against the resolved target
    /** The set of supported options is not known until the connection has been resolved and a target scheme
        selected, so the framework's own unknown-option check cannot be applied to this handler
    */
    private bool selfValidatesOptionsImpl() {
        return True;
    }

    #! The domains of the local files and locations that the caller names in its options (qore#7806)
    /** The connection's policy decides the location that it resolves to, with the options that it gives
        (FileLocationCallerExemption); an option that the caller adds and that names a local file or a location (such
        as \c ssl_cert_path) is the caller's, so it is judged before the connection is resolved, whatever the handler
        that the location resolves to, also by checkCallerLocation(); a connection that fixes the option refuses
        another value than its own after that (qore#8931)
    */
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        return AbstractFileLocationHandler::getOptionCallerDomains(opts);
    }

    #! Returns @ref True if the target is a local file whose path the calling code may not know
    private:internal static bool hidesPath(hash<ResolvedLocation> r) {
        return r.scheme == "file" && !SandboxManager::callerMayReceiveHostSecrets();
    }

    #! Raises an error of a local file with the connection's location for code that may not know the file's path
    /** The connection gives the path of the file; see @ref Util::get_expanded_path_error()
        "get_expanded_path_error()".  Returns if the error can be given as it is.

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param r the resolved target
        @param ex the error
    */
    private:internal static throwError(string scheme, string location, hash<ResolvedLocation> r,
            hash<ExceptionInfo> ex) {
        if (r.scheme == scheme && ex.desc.typeCode() == NT_STRING) {
            # the handler of the connection knows only the path: the error names the location as the caller gave it
            string from = AbstractFileLocationHandler::getRequestedLocation(scheme, r.location);
            string to = AbstractFileLocationHandler::getRequestedLocation(scheme, location);
            # only the whole location, which a space or a colon follows
            foreach string end in ((" ", ":")) {
                if (ex.desc.find(from + end) >= 0) {
                    throw ex.err, replace(ex.desc, from + end, to + end), ex.arg;
                }
            }
        }
        if (r.scheme != "file") {
            return;
        }
        if (*hash<auto> e = get_expanded_path_error(scheme + "://" + location, r.location, ex)) {
            throw e.err, e.desc, e.arg;
        }
    }

    #! Resolves a connection location to a target handler, location, and options
    /** @param scheme the scheme being used
        @param location the location string without the scheme; \c "<connection-name>/<path>"
        @param opts the location options
        @param write @ref True if the location will be written to

        @return the resolved target

        @throw LOCATION-ERROR the location cannot be parsed; the connection is not allowed, cannot be resolved, or
        does not support file locations; an option is not supported by the resolved target
    */
    private hash<ResolvedLocation> resolve(string scheme, string location, *hash<auto> opts, bool write) {
        string conn_name;
        string path;
        FileLocationHandlerConnection::parseLocation(scheme, location, \conn_name, \path);

        if (!FileLocationHandler::connectionAllowed(conn_name, write)) {
            # the connection name is the text of the location before its path, which can hold user information: it
            # is given as for display, with any password masked (qore#9022)
            throw "LOCATION-ERROR", sprintf("connection %y may not be used in file locations",
                mask_diagnostic_url(conn_name));
        }

        # a read with a method other than GET or HEAD can change data on the server, so the connection must be
        # allowed for writing (qore#8931)
        if (!write && FileLocationHandlerConnection::isWriteMethod(opts.method)
            && !FileLocationHandler::connectionAllowed(conn_name, True)) {
            throw "LOCATION-ERROR", sprintf("connection %y may not be used in file locations with a request method "
                "other than GET or HEAD, as it may not be written to", conn_name);
        }

        object conn = getConnection(conn_name);

        # tier 1a: redirect to an existing scheme's handler
        *hash<auto> redirect = conn.getFileLocationRedirect(path, write);
        if (redirect) {
            checkRedirectTarget(scheme, conn_name, path, conn, redirect, write);
            AbstractFileLocationHandler handler = FileLocationHandler::getHandler(redirect.scheme);

            return <ResolvedLocation>{
                "handler": handler,
                "scheme": redirect.scheme,
                "location": redirect.location,
                "opts": passOptions(scheme, conn_name, path, handler, opts, write, redirect.opts,
                    redirect.fixed_opts, redirect.secret_opts, redirect.limits),
                "conn_opts": redirect.opts,
            };
        }

        # tier 1b: the connection provides a native handler object
        if (conn.supportsFileLocations()) {
            object obj = conn.getFileLocationHandler();
            if (!(obj instanceof AbstractFileLocationHandler)) {
                throw "LOCATION-ERROR", sprintf("connection %y (type %y) returned a file location handler of class "
                    "%y, which does not inherit AbstractFileLocationHandler", mask_diagnostic_url(conn_name),
                    conn.getType(), obj.className());
            }
            AbstractFileLocationHandler handler = cast<AbstractFileLocationHandler>(obj);
            return <ResolvedLocation>{
                "handler": handler,
                "scheme": scheme,
                "location": path,
                # options are validated against the native handler here, exactly as for a tier 1a redirect; the
                # framework skipped its own check because this handler declares that it validates its own options
                "opts": passOptions(scheme, conn_name, path, handler, opts, write),
            };
        }

        # tier 2: the connection's application declares a file API in the data provider action catalog
        *string app = conn.getAppName();
        if (app.val()) {
            *hash<auto> file_api = getAppFileApi(app);
            if (file_api) {
                return <ResolvedLocation>{
                    "handler": new FileLocationHandlerDataProvider(conn, conn_name, app, file_api),
                    "scheme": scheme,
                    "location": path,
                    "opts": opts,
                };
            }
        }

        throw "LOCATION-ERROR", sprintf("connection %y (type %y%s) does not support file locations; the connection "
            "provides no location redirect, no native file location handler, and %s", mask_diagnostic_url(conn_name),
            conn.getType(),
            app.val() ? sprintf(", app %y", app) : "",
            app.val()
                ? sprintf("application %y has not registered a data provider file API", app)
                : "the connection serves no data provider application");
    }

    #! Returns @ref True if the given request method option is a method other than GET or HEAD
    private static bool isWriteMethod(auto method) {
        # "\z" and not "$", which also matches before a final newline
        return exists method && method.toString().upr() !~ /^(GET|HEAD)\z/;
    }

    #! Refuses a redirect whose location names another target than the connection's (qore#8931)
    /** The target handler parses \c "<scheme>://<location>" with @ref Qore::parse_url() "parse_url()", which takes a
        \c ":" followed by a \c "\@" anywhere in the string, also in the path, for user information
        (<a href="https://github.com/qoretechnologies/qore/issues/3457">issue 3457</a>), so a path could change the
        host, port or credentials of the location.  The location is parsed in the same way and compared with the
        location that the connection gives for a plain path; a location that names no host (such as a \c file
        location) is not checked

        @param scheme the scheme being used
        @param conn_name the connection name
        @param path the path within the connection
        @param conn the connection
        @param redirect the redirect for \a path
        @param write @ref True if the location will be written to

        @throw LOCATION-ERROR the location names another host, port, user name or password than the connection's

        @note The error does not give the location, which carries credentials
    */
    private static checkRedirectTarget(string scheme, string conn_name, string path, object conn,
            hash<auto> redirect, bool write) {
        *hash<auto> ref_redirect = conn.getFileLocationRedirect(TargetReferencePath, write);
        *hash<auto> want = FileLocationHandlerConnection::getTarget(ref_redirect.scheme, ref_redirect.location);
        # the locations of a connection that names no host (such as file locations) are not checked; a location
        # of a connection that cannot be parsed fails in the target handler
        if (!want.host.val()) {
            return;
        }
        *hash<auto> got = FileLocationHandlerConnection::getTarget(redirect.scheme, redirect.location);
        bool same = exists got && redirect.scheme == ref_redirect.scheme;
        if (same) {
            foreach string key in (keys want) {
                if (want{key} !== got{key}) {
                    same = False;
                    break;
                }
            }
        }
        if (!same) {
            throw "LOCATION-ERROR", sprintf("location %y: the path of a location of connection %y cannot change the "
                "host, port or user information of the connection", sprintf("%s://%s/%s", scheme, conn_name, path),
                conn_name);
        }
    }

    #! Returns the host, port, user name and password of a location as the target handler finds them
    private static *hash<auto> getTarget(*string scheme, *string location) {
        if (!scheme.val() || !exists location) {
            return;
        }
        try {
            hash<UrlInfo> url = parse_url(scheme + "://" + location);
            return {
                "host": url.host,
                "port": url.port,
                "username": url.username,
                "password": url.password,
            };
        } catch (hash<ExceptionInfo> ex) {
            # a location that cannot be parsed names no target that could be checked
        }
    }

    #! Validates and returns the options to pass on to a resolved target handler
    /** @param scheme the scheme being used
        @param conn_name the connection name
        @param path the path within the connection
        @param handler the target handler
        @param opts the location options
        @param write @ref True if the location will be written to
        @param add options supplied by the connection, which the location options override
        @param fixed the options of \a add that the location options cannot change: a location option with one of
        these names is accepted only if its converted value is the one in \a add, and is refused if \a add has no
        value for it (qore#8744)
        @param secret the options of \a fixed whose value is secret: a location option with one of these names and
        a value is refused whatever its value, so that a location cannot test a guess; one without a value is
        accepted only if \a add has none either (qore#8931)
        @param limits the limits of the connection's creator for size options, by option name: applied to the result,
        after the options were compared with those of \a add (qore#10305)

        @return the options to pass to the target handler

        @throw LOCATION-ERROR an option is not supported by the target handler; a location option sets another value
        for an option of \a fixed

        @note The location reported in an option error is built from the connection name and path rather than
        from the target location, which may carry credentials
    */
    private *hash<auto> passOptions(string scheme, string conn_name, string path,
            AbstractFileLocationHandler handler, *hash<auto> opts, bool write, *hash<auto> add,
            *list<string> fixed, *list<string> secret, *hash<string, int> limits) {
        # options declared by this handler are consumed here; everything else is passed through to the target
        hash<auto> pass = (opts ?? {}) - (keys ConnectionLocationOpts);
        # ... except options that this handler and the target both declare, which must be forwarded
        *hash<string, hash<FileHandlerOptionInfo>> target_opt_info = write
            ? handler.getWriteOptions()
            : handler.getReadOptions();
        if (exists opts.encoding && target_opt_info.encoding) {
            pass.encoding = opts.encoding;
        }

        # NOTE: options from the location string take precedence over options supplied by the connection; the
        # caller wrote the former explicitly, except for the options that the connection fixes
        string loc = sprintf("%s://%s/%s", scheme, conn_name, path);
        *hash<auto> rv = FileLocationHandler::checkOptions(loc, handler, add + pass, !write);
        # a secret option is refused with any value, with the same error as another value (qore#8931)
        foreach string key in (secret) {
            if (pass.hasKey(key) && (exists pass{key} || exists add{key})) {
                throw "LOCATION-ERROR", sprintf("location %y: connection %y sets the %y option of its locations; "
                    "the location's %y option cannot set another value; use a connection with that setting instead",
                    loc, conn_name, key, key);
            }
        }
        foreach string key in (fixed) {
            # the converted value of the location's option must be the connection's (qore#8744)
            if (pass.hasKey(key) && rv{key} !== add{key}) {
                throw "LOCATION-ERROR", sprintf("location %y: connection %y sets the %y option of its locations; "
                    "the location's %y option cannot set another value; use a connection with that setting instead",
                    mask_diagnostic_url(loc), mask_diagnostic_url(conn_name), key, key);
            }
        }
        foreach hash<auto> i in (limits.pairIterator()) {
            # no value and 0 mean that there is no limit
            if (target_opt_info{i.key} && (!rv{i.key} || rv{i.key} > i.value)) {
                rv{i.key} = i.value;
            }
        }
        return rv;
    }

    #! Returns the file API registered for the given application, if any
    /** The \c DataProvider module is loaded dynamically, as this module declares no dependency on it

        @param app the application name

        @return the file API registered for the application, if any
    */
    private *hash<auto> getAppFileApi(string app) {
        try {
            load_module("DataProvider");
        } catch (hash<ExceptionInfo> ex) {
            # the DataProvider module is unavailable, so no application can have registered a file API
            return;
        }
        return call_static_method("DataProvider::DataProviderActionCatalog", "getAppFileApi", app);
    }

    #! Splits a connection location into the connection name and the path
    /** @param scheme the scheme being used; used in error messages
        @param location the location string without the scheme
        @param conn_name a reference to the connection name
        @param path a reference to the path

        @throw LOCATION-ERROR the location has no connection name or no path
    */
    private static parseLocation(string scheme, string location, reference<string> conn_name,
            reference<string> path) {
        int pos = location.find("/");
        if (pos == -1) {
            # the location is given as for display, with any password masked (qore#9022)
            throw "LOCATION-ERROR", sprintf("%s location %y has no path; the format is "
                "\"%s://<connection-name>/<path>\"", scheme, mask_diagnostic_url(scheme + "://" + location), scheme);
        }
        conn_name = location.substr(0, pos);
        if (!conn_name.val()) {
            throw "LOCATION-ERROR", sprintf("%s location %y has an empty connection name; the format is "
                "\"%s://<connection-name>/<path>\"", scheme, mask_diagnostic_url(scheme + "://" + location), scheme);
        }
        path = location.substr(pos + 1);
        if (!path.val()) {
            throw "LOCATION-ERROR", sprintf("%s location %y has an empty path; the format is "
                "\"%s://<connection-name>/<path>\"", scheme, mask_diagnostic_url(scheme + "://" + location), scheme);
        }
    }

    #! Returns the connection object for the given connection name
    /** The \c ConnectionProvider module is loaded dynamically here; this module declares no dependency on it, as
        \c FileLocationHandler is a leaf utility that sits below \c ConnectionProvider in the dependency graph

        @param conn_name the connection name

        @return the connection object

        @throw LOCATION-ERROR the \c ConnectionProvider module cannot be loaded, or the connection is unknown
    */
    private object getConnection(string conn_name) {
        try {
            load_module(ConnectionProviderModule);
        } catch (hash<ExceptionInfo> ex) {
            throw "LOCATION-ERROR", sprintf("cannot resolve connection %y; the %s module cannot be loaded: %s: %s",
                mask_diagnostic_url(conn_name), ConnectionProviderModule, ex.err, ex.desc), ex.arg;
        }

        # NOTE: QORE_CONNECTION_PROVIDERS is deliberately not checked here.  ENV is a per-Program snapshot taken at
        # Program creation, so this module's ENV is not necessarily the one ConnectionProvider sees; checking here
        # could reject a resolvable connection.  get_connection() performs the check in the right context and its
        # message names the environment variable, which is preserved in the wrapped description below
        try {
            return call_function("ConnectionProvider::get_connection", conn_name);
        } catch (hash<ExceptionInfo> ex) {
            # get_connection() gives the name masked in its own message (qore#9022)
            throw "LOCATION-ERROR", sprintf("cannot resolve connection %y: %s: %s", mask_diagnostic_url(conn_name), ex.err,
                ex.desc), ex.arg;
        }
    }
}
}

namespace Priv {
#! A connection location resolved to a target handler
hashdecl ResolvedLocation {
    #! The handler that will service the request
    FileLocationHandler::AbstractFileLocationHandler handler;

    #! The scheme to pass to the handler
    string scheme;

    #! The location string to pass to the handler, without the scheme
    /** @note may contain credentials; never place this value in an error message or log entry
    */
    string location;

    #! The options to pass to the handler
    *hash<auto> opts;

    #! The options that the connection gives, without those of the caller (qore#6959)
    /** The functional domains of the handler with these options are those that the connection's policy decides; the
        caller's own options are checked against the caller
    */
    *hash<auto> conn_opts;
}
}
