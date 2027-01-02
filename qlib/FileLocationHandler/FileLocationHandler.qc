# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandler.qc module for returning file data from a URL-like location string

/*  FileLocationHandler Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
#! File handler option info
public hashdecl FileHandlerOptionInfo {
    #! The option value type: \c "string", \c "bool", or \c "int"
    string type;

    #! Required flag
    bool required = False;

    #! The option description
    string desc;

    #! Default value, if any
    auto default_value;

    #! Set if the whole value can be a credential and must not be shown, ex: a proxy URL with a password
    /** @since FileLocationHandler 3.23
    */
    bool sensitive = False;

    #! For options with entries: the rule that says which entries are sensitive, if any
    /** The value is the name of a rule of the \c SensitiveOptionEntries class of the \c DataProvider module:
        \c "http-headers" for a hash of HTTP headers, or \c "client-options" for a hash of client options.  It is a
        string, as this module does not depend on the \c DataProvider module.  This module itself shows no option
        values; code that does so uses the declaration of that module for the rule:
        \c SensitiveOptionEntries::HttpHeaderEntries or \c SensitiveOptionEntries::ClientOptionEntries, which also
        has the names of entries that are always sensitive.

        @since FileLocationHandler 3.23
    */
    *string sensitive_entries_rule;
}

#! File handler info
public hashdecl FileHandlerInfo {
    #! The schema handled
    string scheme;
    #! Read options, if any
    *hash<string, hash<FileHandlerOptionInfo>> read_options;
    #! Write options, if any
    *hash<string, hash<FileHandlerOptionInfo>> write_options;
}

#! Information about an HTTP redirect followed while retrieving a resource
/** @see @ref filelocationhandler_resources

    @since FileLocationHandler 3.0
*/
public hashdecl HttpFileRedirectInfo {
    #! The absolute URL of the request that received the redirect response
    string request_url;

    #! The HTTP status code of the redirect response
    int status_code;

    #! The \c Location header value exactly as received
    string location;

    #! The absolute URL that \c location was resolved to and that was requested next; it never has a fragment
    string target_url;

    #! The headers of the redirect response with lower-case names, each with the list of values received
    hash<string, list<string>> headers = {};
}

#! HTTP information about a retrieved resource
/** @see @ref filelocationhandler_resources

    @since FileLocationHandler 3.0
*/
public hashdecl HttpFileResourceInfo {
    #! The HTTP status code of the final response
    int status_code;

    #! The headers of the final response with lower-case names, each with the list of values received
    /** Repeated headers such as \c Set-Cookie keep each value separately.  The headers describe the response
        as sent: \c Content-Length and \c Content-Encoding describe the transferred representation, not
        @ref FileResourceResult::data "data", which has any content encoding decoded
    */
    hash<string, list<string>> headers = {};

    #! The redirects followed, from the first response to the last redirect followed
    list<hash<HttpFileRedirectInfo>> redirects = ();
}

#! Information about a retrieved resource
/** @see @ref filelocationhandler_resources

    @since FileLocationHandler 3.0
*/
public hashdecl FileResourceInfo {
    #! The location as requested, without any location options and without user information
    /** This is a location string as accepted by this module, not necessarily an absolute URI; for example, a
        local file can be requested with a relative path.

        It is \c "<masked>" for a location that @ref Qore::parse_url() "parse_url()" refuses or that could still hold
        a password without its user information (see
        @ref FileLocationHandler::AbstractFileLocationHandler::removeUserInfo() "removeUserInfo()"), also when the
        location has no user information, such as one with a \c ":" before an \c "@" in its fragment; it is for
        display, and code that needs the location, for example as a base for relative references when
        \c effective_location is not set, uses the location that it requested
    */
    string requested_location;

    #! The absolute URI that produced the returned data, without a fragment, or @ref nothing if not known
    /** For HTTP locations this is the URL of the final response after any redirects; for local files it is an
        absolute \c file:// URI.  Resolve relative references in the returned data against this URI (RFC 3986
        section 5.1.3).  Handlers that cannot observe where the data came from, such as custom handlers that
        only provide data, leave it unset rather than report the requested location.

        It is also not set for a local file if environment variables were replaced in the location or a connection
        gave the path, and the calling code may not receive the values of the host (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets()
        "SandboxManager::callerMayReceiveHostSecrets()"); such code makes the location of another file from the one
        that it requested (see @ref filelocationhandler_resources)
    */
    *string effective_location;

    #! The media type of the data declared by the transport, in lower case and without parameters, if any
    *string media_type;

    #! The character encoding of the data declared by the transport, if any
    /** For HTTP locations this is the \c charset parameter of the \c Content-Type header; the data is never
        converted, so consumers decide how to interpret it
    */
    *string charset;

    #! HTTP information about the retrieval; set only for HTTP-based locations
    *hash<HttpFileResourceInfo> http;

    #! Handler-specific information, if any
    /** Each handler documents the keys it sets; keys are namespaced by handler to avoid collisions
    */
    *hash<auto> extra;
}

#! A retrieved resource with its metadata
/** @see @ref filelocationhandler_resources

    @since FileLocationHandler 3.0
*/
public hashdecl FileResourceResult {
    #! The data retrieved, after any transfer or content decoding and before any character decoding
    /** Empty data is an empty binary value
    */
    binary data = binary();

    #! Information about the resource
    hash<FileResourceInfo> info;
}

#! The text of a file and the way that it came
/** @note An address can hold a login or a token, for example in its query: do not put one into an error or a log

    @since FileLocationHandler 3.11
*/
public hashdecl FileTextResult {
    #! The text, as @ref FileLocationHandler::FileLocationHandler::getTextFileFromLocation() "getTextFileFromLocation()"
    #! returns it
    string text = "";

    #! The location as requested; see @ref FileResourceInfo::requested_location
    string requested_location;

    #! The absolute URI that produced the text, or @ref nothing if not known; see
    #! @ref FileResourceInfo::effective_location
    *string effective_location;

    #! The redirects followed, from the first one to the last one; empty for a location that has none, such as a file
    list<hash<HttpFileRedirectInfo>> redirects = ();
}

#! The connection policy's exemption of the location that a conn location resolves to (qore#6959)
/** Not exported: only this module's code can create one.  The \c conn handler creates one for the handler and scheme
    that the connection resolves a location to, just before it gives the location to that handler; the handler's
    caller check takes it at once (take()), so it covers that call only, and the object removes it when it goes out of
    scope if it was not taken.  The exemption is kept in a static member of this class, by thread, so code outside the
    class can neither read nor create it (a class that other code declares with the same name and signature has static
    members of its own), as with HttpClientIo's caller exemption
*/
#! The value of the option that an option string that is not a hash of options gives: its text taken as an option name
/** The option is named in no error, as the text can hold credentials; checkOptions() sets it to @ref True if it is a
    supported option of the handler, and refuses it as \c "<masked>" if not (qore#8827)
*/
hashdecl FileLocationWordOption {
    bool word = True;
}

class FileLocationCallerExemption {
    private:internal {
        #! the token of this exemption; the exemption of the thread while it is held
        FileLocationCallerToken token;

        #! the key of this exemption's thread
        string tid = string(gettid());

        #! the exemptions held, by thread
        static hash<string, FileLocationCallerToken> active = {};

        #! the lock of \c active
        static Mutex lock();
    }

    #! Grants the exemption from the given domains for the next call of the handler for the scheme in this thread
    /** @param domains the domains that the connection's policy decides: those of the handler for the scheme with the
        options that the connection gives; the options that the caller gives are checked (qore#6959)
    */
    constructor(AbstractFileLocationHandler handler, string scheme, int domains) {
        token = new FileLocationCallerToken(handler, scheme, domains);
        AutoLock al(lock);
        active{tid} = token;
    }

    #! Removes the exemption if it was not taken
    /** Also if the calling code has used up the time that its cleanups have after a limit of its sandbox: the lock
        would raise the limit again, and the exemption would stay for a later call of the thread
    */
    destructor() {
        defer_thread_cancel(\removeIntern());
    }

    #! Removes the exemption if it was not taken; called with interrupts deferred
    private:internal removeIntern() {
        AutoLock al(lock);
        if (active{tid} === token) {
            remove active{tid};
        }
    }

    #! Takes the exemption of the thread: returns the domains that it exempts if it is for the given handler and
    #! scheme, else 0
    static int take(AbstractFileLocationHandler handler, string scheme) {
        *FileLocationCallerToken t;
        {
            AutoLock al(lock);
            t = remove active{string(gettid())};
        }
        return t ? t.getDomains(handler, scheme) : 0;
    }
}

#! The token of a FileLocationCallerExemption; not exported
class FileLocationCallerToken {
    private:internal {
        AbstractFileLocationHandler handler;
        string scheme;
        int domains;
    }

    constructor(AbstractFileLocationHandler handler, string scheme, int domains) {
        self.handler = handler;
        self.scheme = scheme;
        self.domains = domains;
    }

    #! returns the domains exempted for the handler and scheme, 0 if the token is for another handler or scheme
    int getDomains(AbstractFileLocationHandler handler, string scheme) {
        return (self.handler == handler && self.scheme == scheme) ? domains : 0;
    }
}

#! Returns a value for an error message, as \c "%y" writes it (qore#9006)
/** A string that is not valid in its encoding cannot be written as text: writing it with \c "%y" gives its invalid
    bytes (UTF-8), or raises \c ENCODING-CONVERSION-ERROR (UTF-16), so it is described instead; the strings of a list
    are described one by one, so that the others are still given
*/
string sub location_error_text(auto value) {
    if (value.typeCode() == NT_LIST) {
        return "[" + (value ? (foldl $1 + ", " + $2, (map location_error_text($1), value)) : "") + "]";
    }
    try {
        string text = sprintf("%y", value);
        if (text.isEncodingValid()) {
            return text;
        }
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "ENCODING-CONVERSION-ERROR") {
            rethrow;
        }
    }
    return value.typeCode() == NT_STRING
        ? "a string that is not valid in its encoding"
        : sprintf("a %s that holds a string that is not valid in its encoding", value.type());
}

#! Returns the value of a \c bool location option, which must be a boolean value; not exported
/** The one rule of a \c bool location option, for the options of a location string
    (FileLocationHandler::checkOptions()) and for those given to the read and write methods of a handler
    (qore#8857, qore#8897, qore#8909):
    - a \c bool is returned as it is
    - an \c int is converted with @ref Qore::boolean() "boolean()"
    - a string is converted with @ref Util::parse_boolean_strict() "parse_boolean_strict()"; any other string,
      including an empty or whitespace-only string, raises \c LOCATION-ERROR
    - a value of any other type (such as a list, a hash, a float, a number, a binary, a date or @ref NULL) raises
      \c LOCATION-ERROR

    The error names the location (masked) and the option, and for a value of another type the type, but never the
    value

    @param location the location, for the error; it is masked with @ref Util::mask_diagnostic_url() "mask_diagnostic_url()"
    @param opt the name of the option
    @param val the value of the option

    @return the boolean value of the option

    @throw LOCATION-ERROR \a val is a string that is not a boolean value or a value that is neither a \c bool, an
    \c int nor a string
*/
bool sub location_bool_option(string location, string opt, auto val) {
    switch (val.typeCode()) {
        case NT_BOOLEAN:
            return val;
        case NT_INT:
            return boolean(val);
        case NT_STRING: {
            # only the spellings of a boolean value are accepted; any other string, including an empty one, raises
            # an error: taking it as False would, for example, turn off the TLS verification of an ssl_verify_cert
            # option (qore#8857)
            *bool b = parse_boolean_strict(val);
            if (!exists b) {
                # the value is not given, as for a value of another type below
                throw "LOCATION-ERROR", sprintf("file location %y option %y was passed with a string that is not a "
                    "boolean value; expecting for example \"true\", \"false\", \"yes\", \"no\", \"1\" or \"0\"",
                    mask_diagnostic_url(location), opt);
            }
            return b;
        }
    }
    # any other type, such as a list, a hash, a float, a binary or a date, is refused: the lax conversion took an
    # empty list or hash or 0.0 as False, which turned off the TLS verification of an ssl_verify_cert option
    # (qore#8897)
    throw "LOCATION-ERROR", sprintf("file location %y option %y was passed with a value of type %y, which is not a "
        "boolean value; expecting a bool, an int or a string such as \"true\", \"false\", \"yes\", \"no\", \"1\" or "
        "\"0\"", mask_diagnostic_url(location), opt, val.type());
}

#! Returns the value of an \c int location option, which must be an integer; not exported
/** The one rule of an \c int location option, for the options of a location string
    (FileLocationHandler::checkOptions()) and for those given to the read and write methods of a handler
    (qore#8909):
    - an \c int is returned as it is
    - a string is accepted only if the whole string is an integer in decimal notation: an optional \c "-" and digits,
      with no leading zero (except \c "0" itself), no sign other than \c "-", no white space, and a value that fits
      an \c int; any other string raises \c LOCATION-ERROR
    - for an option that is a file mode (\a octal is @ref True), a string with a leading zero is an octal number, as
      the literal \c 0660 is in Qore code, and must be a \c 0 and one to four octal digits: \c "0660" is the int 432.
      An option string gives \c 0660 as the string \c "0660" (\c {file_permissions=0660}), which the lax conversion
      took as the decimal 660, another file mode (octal 1224: world-readable and sticky)
    - a value of any other type (such as a list, a hash, a float, a number, a bool, a binary, a date or @ref NULL)
      raises \c LOCATION-ERROR

    The lax conversion of a string by \c toInt() also took an empty hash, a list or a string such as \c "10MB" or
    \c "garbage" as 0 or 10, which turned off the limit of a \c max_file_len option

    The error names the location (masked) and the option, and for a value of another type the type, but never the
    value

    @param location the location, for the error; it is masked with @ref Util::mask_diagnostic_url() "mask_diagnostic_url()"
    @param opt the name of the option
    @param val the value of the option
    @param octal @ref True if a string with a leading zero is an octal number (a file mode)

    @return the integer value of the option

    @throw LOCATION-ERROR \a val is a string that is not an integer as above or a value that is neither an \c int nor
    a string
*/
int sub location_int_option(string location, string opt, auto val, bool octal = False) {
    switch (val.typeCode()) {
        case NT_INT:
            return val;
        case NT_STRING: {
            # a string that is not valid in its encoding is no integer, and cannot be matched
            if (val.isEncodingValid()) {
                if (octal && val =~ /^0[0-7]{1,4}$/) {
                    return val.toInt(8);
                }
                if (val =~ /^(?:0|-?[1-9][0-9]*)$/) {
                    int i = val.toInt();
                    # a value out of the range of an int is clamped by the conversion, so it does not read back
                    if (string(i) == val) {
                        return i;
                    }
                }
            }
            throw "LOCATION-ERROR", sprintf("file location %y option %y was passed with a string that is not an "
                "integer in decimal notation (no leading zero, sign other than \"-\", white space or other "
                "characters)%s", mask_diagnostic_url(location), opt,
                octal ? "; a file mode is also an octal number with a leading zero, such as 0660" : "");
        }
    }
    throw "LOCATION-ERROR", sprintf("file location %y option %y was passed with a value of type %y, which is not an "
        "integer; expecting an int or a string of digits", mask_diagnostic_url(location), opt, val.type());
}

#! The abstract file location handler class
public class AbstractFileLocationHandler {
    private:internal {
        #! the token of the names of the directories of the virtual working directory of getFileUri() (qore#7586)
        static string cwd_token = get_random_string(12, 1).lwr();

        #! the number of parent directories of the virtual working directory beyond those that a path names
        const VirtualCwdSlack = 8;

        #! the maximum number of parent directories of the virtual working directory (a path naming more is refused)
        const VirtualCwdMaxLevel = 4096;
    }

    public {
        #! The \c encoding_errors read option of the handlers that read text
        /** See @ref filelocationhandler_encoding_errors

            @since FileLocationHandler 3.0
        */
        const EncodingErrorsOption = <FileHandlerOptionInfo>{
            "type": "string",
            "default_value": ENCODING_ERRORS_RAISE,
            "desc": "what text read that is not valid in its encoding gives: `raise` (the default) raises "
                "`INVALID-ENCODING`, `latin1` returns it as `ISO-8859-1`, `keep` returns it without a check (read)",
        };
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the string of the file's contents, if it can be retrieved

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing
    */
    string getTextFile(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getTextFileImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing
    */
    binary getBinaryFile(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getBinaryFileImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing
    */
    Qore::AbstractPollOperation getIoPollerForLocation(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getIoPollerForLocationImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Retrieves a resource and its metadata from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the resource's data and metadata; see @ref filelocationhandler_resources

        @since FileLocationHandler 3.0

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing
    */
    hash<FileResourceResult> getResource(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getResourceImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Retrieves a text file and the way that it came from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the text, as @ref getTextFile() returns it, and its metadata; see @ref filelocationhandler_resources

        @throw LOCATION-ERROR a read option of the handler has a value that is not valid or is missing, as with
        @ref getTextFile()

        @since FileLocationHandler 3.11
    */
    hash<FileTextResult> getTextResource(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getTextResourceImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Returns an I/O poller to retrieve a resource and its metadata from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata; see
        @ref filelocationhandler_resources

        @since FileLocationHandler 3.0

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing
    */
    Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePoller(string scheme, string location,
            *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getResourcePollerImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Returns a string stream for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing

        @note The data is read in the background and added to the input stream backing the stream reader
    */
    Qore::StreamReader getStreamReader(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getStreamReaderImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved

        @throw LOCATION-ERROR a \c bool read option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int read option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required read option is missing

        @note The data is read in the background and added to the input stream
    */
    Qore::InputStream getBinaryStream(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getBinaryStreamImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Returns @ref True if the data at the given location can be read only once
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return @ref True if the data can be read only once; see
        @ref FileLocationHandler::FileLocationHandler::isReadOnceLocation() "FileLocationHandler::isReadOnceLocation()"

        @throw LOCATION-ERROR see getBinaryStream()

        @since %FileLocationHandler 3.27
    */
    bool isReadOnce(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return isReadOnceImpl(scheme, location, normalizeOptions(scheme, location, opts, True));
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @throw LOCATION-ERROR a \c bool write option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int write option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required write option is missing
    */
    writeFile(string scheme, string location, data contents, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return writeFileImpl(scheme, location, contents, normalizeOptions(scheme, location, opts, False));
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @throw LOCATION-ERROR a \c bool write option of the handler is given a string that is not a boolean
        value or a value that is neither a \c bool, an \c int nor a string (see
        @ref filelocationhandler_bool_options); an \c int write option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float (\c 100.0) or a relative
        date (\c 5s) (see @ref filelocationhandler_option_defaults); a required write option is missing

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object may be written in the background; to ensure that the data
          has been written to the target, call OutputStreamWrapper::waitForIo()
    */
    OutputStreamWrapper getOutputStream(string scheme, string location, *hash<auto> opts) {
        checkCaller(scheme, opts);
        return getOutputStreamImpl(scheme, location, normalizeOptions(scheme, location, opts, False));
    }

    #! Returns the functional domains that the handler uses for the code that calls it for the given scheme
    /** A caller restricted from any of them (see @ref Qore::SandboxManager::isCallerRestricted()
        "SandboxManager::isCallerRestricted()") cannot read or write a location of the scheme with the handler:
        - the \c file handler: @ref Qore::DOM_FILESYSTEM "DOM_FILESYSTEM"
        - the \c http, \c https, \c ftp, \c ftps, \c sftp, \c rest and \c rests handlers:
          @ref Qore::DOM_NETWORK "DOM_NETWORK", unless the handler is bound to a client that code not restricted from
          the network bound it to (see isBound()): such a handler, given to restricted code, keeps working for it as
          the capability of the code that bound it, while the module's default handlers are not bound and refuse a
          restricted caller; and @ref Qore::DOM_FILESYSTEM "DOM_FILESYSTEM" when the options
          name local files that the handler reads for the caller (the \c ssl_cert_path and \c ssl_key_path options of
          the \c http, \c https, \c rest and \c rests handlers, the \c ssh2_private_key and \c ssh2_public_key
          options of the \c sftp handler), and the domains of the location of the \c swagger option of the \c rest
          and \c rests handlers (its schema, which the handler reads for the caller; a path without a scheme is a
          local file)
        - the \c conn handler: the domains of the options above that the caller adds to the location (they replace
          the connection's own), and @ref Qore::DOM_NETWORK "DOM_NETWORK" for a \c proxy option that the caller adds;
          the connection's policy decides the rest (see
          @ref FileLocationHandler::setConnectionFilter()): the handler that the connection gives the location to does
          not refuse the domains that it uses with the options of the connection
        - other handlers, such as those of the \c data scheme and the handlers that host code registers: none, by
          default: the handler applies its own policy

        A caller restricted from more than one of the domains is refused with the names of all of them.

        @param scheme the scheme being used
        @param opts the location options

        @return the @ref Qore::functional_domain_constants "functional domains" of the handler for the scheme, as a
        bitmask of \c DOM_* constants

        @throw LOCATION-ERROR a location that an option gives (such as \c swagger) cannot be parsed or has an unknown
        scheme

        @since %FileLocationHandler 3.0
    */
    int getCallerDomains(string scheme, *hash<auto> opts) {
        return getCallerDomainsImpl(scheme, opts);
    }

    #! Gets supported read options
    /** @return supported read options
    */
    hash<string, hash<FileHandlerOptionInfo>> getReadOptions() {
        return getReadOptionsImpl();
    }

    #! Gets supported write options
    /** @return supported write options
    */
    hash<string, hash<FileHandlerOptionInfo>> getWriteOptions() {
        return getWriteOptionsImpl();
    }

    #! Returns @ref True if the handler validates location options itself
    /** Handlers that return @ref True are responsible for validating location options themselves;
        @ref FileLocationHandler::FileLocationHandler::getInfo() "FileLocationHandler::getInfo()" will not reject
        unknown options before dispatching to the handler.

        This is required by handlers that cannot know the effective set of supported options until the location has
        been resolved; @ref FileLocationHandler::FileLocationHandlerConnection "FileLocationHandlerConnection" is the
        motivating case, as the options accepted depend on the connection named in the location string.

        Default value processing and required option checks are performed for all handlers regardless of this value.

        @return @ref True if the handler validates location options itself

        @since FileLocationHandler 3.0
    */
    bool selfValidatesOptions() {
        return selfValidatesOptionsImpl();
    }

    #! Returns @ref True if the handler is bound to an already-authenticated client
    /** A bound handler treats the location as a URI path on its client's target rather than as a URL, and therefore
        accepts only the options that still apply once there is no client to construct; see
        @ref FileLocationHandler::FileLocationHandler::getHttpHandlerForClient() "FileLocationHandler::getHttpHandlerForClient()".

        @return @ref True if the handler is bound to an already-authenticated client

        @since FileLocationHandler 3.0
    */
    bool isBound() {
        return isBoundImpl();
    }

    #! Returns the functional domains that the handler uses for the code that calls it for the given scheme
    /** @see getCallerDomains()
    */
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        return 0;
    }

    #! Returns the options given to a read or write method, checked and normalized as those of a location string
    /** The read and write methods can be called without a location string (as with a handler returned by
        @ref FileLocationHandler::FileLocationHandler::getHandler() "FileLocationHandler::getHandler()"), so their
        options are checked with
        @ref FileLocationHandler::FileLocationHandler::checkOptions() "FileLocationHandler::checkOptions()" too,
        without the unknown-option check: a \c bool option takes only a boolean value (see
        @ref filelocationhandler_bool_options), so that a handler reads only a \c bool; a value such as an empty
        list, \c 0.0 or the string \c "false" was read by truthiness, which, for an \c ssl_verify_cert option, could
        turn TLS verification off (qore#8909).  The default values that the handler declares are not added, so that
        the handler reads only the options that the caller gives (a declared default can conflict with another option
        of the caller, as the \c http_version of a \c rest location does with \c protocol).  Options from a location
        string have been normalized already, with their default values, and are kept as they are

        @throw LOCATION-ERROR a \c bool option is given a string that is not a boolean value or a value that is
        neither a \c bool, an \c int nor a string; an \c int option is given a string that is not an integer in
        decimal notation or a value that is neither an \c int nor a string, such as a float or a relative date (the
        error names the option but not the value); a required option is missing
    */
    private:internal *hash<auto> normalizeOptions(string scheme, string location, *hash<auto> opts, bool read) {
        # a declared default is not added: a handler that is called directly reads only the options that the
        # caller gives, as before the options were checked (qore#8909)
        return FileLocationHandler::checkOptions(scheme + "://" + location, self, opts, read, False, False);
    }

    #! Refuses a caller restricted from the functional domains of the handler for the given scheme (qore#6959)
    /** A \c conn location's handler gives the location to the handler that its connection resolves it to, which
        the connection's policy allows (FileLocationCallerExemption)
    */
    private:internal checkCaller(string scheme, *hash<auto> opts) {
        int exempt = FileLocationCallerExemption::take(self, scheme);
        int dom = getCallerDomainsImpl(scheme, opts) & ~exempt;
        if (!dom || !SandboxManager::isCallerRestricted(dom)) {
            return;
        }
        # the names of the domains that the caller is restricted from
        list<string> denied = get_denied_domain_names(dom, False);
        throw "PERMISSION-DENIED", sprintf("the calling code may not use this %y location, as it is restricted from "
            "the %s functional domain%s", scheme, denied.join(" and "), denied.size() > 1 ? "s" : "");
    }

    #! the names of the functional domains, for the errors of checkCaller()
    const DomainNames = {
        "FILESYSTEM": DOM_FILESYSTEM,
        "NETWORK": DOM_NETWORK,
        "EXTERNAL_INFO": DOM_EXTERNAL_INFO,
        "EXTERNAL_PROCESS": DOM_EXTERNAL_PROCESS,
        "DATABASE": DOM_DATABASE,
        "PROCESS_CONTROL": DOM_PROCESS_CONTROL,
        "THREAD_CONTROL": DOM_THREAD_CONTROL,
        "EMBEDDED_LOGIC": DOM_EMBEDDED_LOGIC,
    };

    private:internal {
        #! the location options of the built-in handlers that name local files, which the handler reads for the caller
        const LocalFileOptions = ("ssl_cert_path", "ssl_key_path", "ssh2_private_key", "ssh2_public_key");

        #! the location options of the built-in handlers that give a location that the handler reads for the caller
        const LocationOptions = ("ssl_ca_file", "swagger");

        #! the location options of the built-in handlers that name a host that the handler connects to for the caller
        const NetworkOptions = ("proxy",);
    }

    #! Returns the functional domains of the location options that name local files or locations
    /** @ref Qore::DOM_FILESYSTEM "DOM_FILESYSTEM" if an option names a local file (LocalFileOptions),
        @ref Qore::DOM_NETWORK "DOM_NETWORK" if an option names a host to connect to (NetworkOptions), and the domains
        of the location that an option gives (LocationOptions, see
        @ref FileLocationHandler::FileLocationHandler::getLocationCallerDomains() "FileLocationHandler::getLocationCallerDomains()")

        @param opts the location options

        @return the domains of the options, as a bitmask of \c DOM_* constants

        @throw LOCATION-ERROR a location that an option gives cannot be parsed or has an unknown scheme
    */
    private static int getOptionCallerDomains(*hash<auto> opts) {
        int rv = 0;
        foreach string opt in (LocalFileOptions) {
            if (opts{opt}.val()) {
                rv |= DOM_FILESYSTEM;
                break;
            }
        }
        foreach string opt in (NetworkOptions) {
            if (opts{opt}.val()) {
                rv |= DOM_NETWORK;
                break;
            }
        }
        foreach string opt in (LocationOptions) {
            auto v = opts{opt};
            if (v.val()) {
                # a value that is not a string is counted as a local file
                rv |= v.typeCode() == NT_STRING
                    ? FileLocationHandler::getLocationCallerDomains(v)
                    : DOM_FILESYSTEM;
            }
        }
        return rv;
    }

    #! Checks text read in its encoding with the given encoding_errors option
    /** Text read in memory, such as the text of a file received over the network and tagged with its encoding, is
        checked here as the text readers of %Qore check the text they read (see @ref encoding_errors): a
        single-byte encoding has no invalid bytes, and the message and byte offset of an \c INVALID-ENCODING error
        are those of a @ref Qore::StreamReader "StreamReader"

        @param text the text read, tagged with its encoding
        @param encoding_errors one of the @ref encoding_errors_constants "encoding error constants": \c "raise" (the default) raises
        \c INVALID-ENCODING, \c "latin1" returns text that is not valid tagged \c ISO-8859-1 with its bytes,
        \c "keep" returns \a text without a check
        @param desc a description of the text for the message of an \c INVALID-ENCODING error, such as the location
        it was read from (without credentials)

        @return \a text, or with \c "latin1" \a text tagged \c ISO-8859-1 if it is not valid in its encoding

        @throw INVALID-ENCODING \a text is not valid in its encoding and \a encoding_errors is \c "raise"
        @throw ENCODING-ERRORS-ERROR an unknown \a encoding_errors value was given

        @since FileLocationHandler 3.0
    */
    static string checkTextEncoding(string text, *string encoding_errors, string desc) {
        switch (encoding_errors ?? ENCODING_ERRORS_RAISE) {
            case ENCODING_ERRORS_KEEP:
                return text;
            case ENCODING_ERRORS_RAISE:
            case ENCODING_ERRORS_LATIN1:
                break;
            default:
                # the message of the core readers
                throw "ENCODING-ERRORS-ERROR", sprintf("unknown encoding_errors value '%s'; expecting one of: "
                    "'raise', 'latin1', 'keep'", encoding_errors);
        }
        if (text.isEncodingValid()) {
            return text;
        }
        # the text is checked by the reader that checks the text read from a file or a stream, which gives the
        # offset of the invalid sequence and does not check a single-byte encoding
        try {
            StreamReader reader(new BinaryInputStream(binary(text)), text.encoding());
            reader.readString(-1);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "INVALID-ENCODING") {
                rethrow;
            }
            if (encoding_errors == ENCODING_ERRORS_LATIN1) {
                return force_encoding(text, "ISO-8859-1");
            }
            # the text was not read by the reader: its method is left out of the message
            string msg = ex.desc;
            msg =~ s/^StreamReader::readString\(\): //;
            throw ex.err, sprintf("%s: %s", desc, msg), ex.arg;
        }
        return text;
    }

    #! Returns a string tagged with the given encoding, if any
    private static string forceEncoding(string str, *string encoding) {
        if (encoding && encoding.lwr() != str.encoding().lwr()) {
            return force_encoding(str, encoding);
        }
        return str;
    }

    #! Returns a location as an absolute URI path
    /** Used by handlers bound to an already-authenticated client, where the location is a path on that client's
        target rather than a URL.  A leading slash is added if missing, since HTTP/2 and HTTP/3 require the
        <tt>:path</tt> pseudo-header to be absolute and a relative path would otherwise be rejected at the transport
        layer rather than reported here.

        @param location the location string

        @return the location as an absolute URI path

        @since FileLocationHandler 3.0
    */
    private static string getUriPath(string location) {
        return location =~ /^\// ? location : "/" + location;
    }

    #! Retrieves a resource and its metadata from the given location
    /** The default implementation reads the data with @ref getBinaryFileImpl() and reports only the requested
        location; handlers that can observe more override this method

        @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private hash<FileResourceResult> getResourceImpl(string scheme, string location, *hash<auto> opts) {
        return <FileResourceResult>{
            "data": getBinaryFileImpl(scheme, location, opts),
            "info": <FileResourceInfo>{
                "requested_location": AbstractFileLocationHandler::getRequestedLocation(scheme, location),
            },
        };
    }

    #! Retrieves a text file and the way that it came from the given location
    /** The default implementation reads the text with @ref getTextFileImpl() and reports only the requested
        location; handlers that can observe more override this method

        @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return the text and the way that it came

        @since FileLocationHandler 3.11
    */
    private hash<FileTextResult> getTextResourceImpl(string scheme, string location, *hash<auto> opts) {
        return <FileTextResult>{
            "text": getTextFileImpl(scheme, location, opts),
            "requested_location": AbstractFileLocationHandler::getRequestedLocation(scheme, location),
        };
    }

    #! Returns an I/O poller to retrieve a resource and its metadata from the given location
    /** The default implementation wraps the poller returned by @ref getIoPollerForLocationImpl() and reports
        only the requested location; handlers that can observe more override this method

        @param scheme the scheme being used
        @param location the location string without the scheme or options
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata

        @since FileLocationHandler 3.0
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        hash<FileResourceInfo> info = <FileResourceInfo>{
            "requested_location": AbstractFileLocationHandler::getRequestedLocation(scheme, location),
        };
        return new FileResourcePollOperation(getIoPollerForLocationImpl(scheme, location, opts),
            hash<FileResourceResult> sub (auto output) {
                return <FileResourceResult>{
                    "data": FileResourcePollOperation::getBinaryOutput(output),
                    "info": info,
                };
            });
    }

    #! Returns the requested location for a location string without its scheme
    /** @param scheme the scheme being used
        @param location the location string without the scheme or options

        @return the location with its scheme and without any user information, or \c "<masked>" for a location that
        @ref Qore::parse_url() "parse_url()" refuses or that could still hold a password without its user information,
        also when it has no user information (see removeUserInfo())

        @since FileLocationHandler 3.0
    */
    static string getRequestedLocation(string scheme, string location) {
        return AbstractFileLocationHandler::removeUserInfo(scheme + "://" + location);
    }

    #! Removes any user information (a user name and password) from a URL-like location string
    /** The user information is found as @ref Qore::parse_url() "parse_url()" and the HTTP client find it, so a
        password can contain unencoded \c ":" and \c "@" characters, but not \c "/", \c "?" or \c "#", which end
        the authority (they must be encoded as \c "%2F", \c "%3F" and \c "%23").  The result is built from the user
        name and password that @ref Qore::parse_url() "parse_url()" returns, never from masked text: a location in
        which it finds no user
        information is returned unchanged, and the user information that it finds is removed as given in the
        location.  A location that @ref Qore::parse_url() "parse_url()" refuses is returned as \c "<masked>", as the
        user information in it cannot be found reliably (see @ref Qore::get_masked_url() "get_masked_url()"), and so
        is a location whose result could still hold a password that the parser does not find, which
        @ref Qore::get_masked_url() "get_masked_url()" would mask in it (such as a password that %Qore 2 read in it,
        or text after a raw \c "#" that it masks as a fail-safe): the result is never given with any text masked.

        @param location a location string

        @return the location string without user information, or \c "<masked>" if it cannot be parsed or if its result
        could hold a password

        @since FileLocationHandler 3.0
    */
    static string removeUserInfo(string location) {
        if (location == "") {
            return location;
        }
        # the result is built from the fields of parse_url(), which the connection uses, and never from the text of
        # mask_diagnostic_url(), which is for display only and can be masked more than the location's user information
        # (qore#8959)
        hash<UrlInfo> url;
        try {
            url = parse_url(location);
        } catch (hash<ExceptionInfo> ex) {
            return "<masked>";
        }
        if (!exists url.username && !exists url.password) {
            return AbstractFileLocationHandler::checkNoHiddenPassword(location);
        }
        *list<*string> parts = (location =~ x/^([A-Za-z][A-Za-z0-9+.-]*:\/\/)(.*)$/s);
        string prefix = parts ? parts[0] : "";
        string rest = parts ? parts[1] : location;
        # parse_url() returns the user name and password as given in the location (it does not decode them)
        string user_info = (url.username ?? "") + (exists url.password ? ":" + url.password : "") + "@";
        if (rest.startsWith(user_info)) {
            return AbstractFileLocationHandler::checkNoHiddenPassword(prefix + rest.substr(user_info.length()));
        }
        # the user information was not found where the parser read it
        return "<masked>";
    }

    #! Returns a location built from the parser's fields, or \c "<masked>" if it could hold a password
    /** get_masked_url() is used only to decide: a location that it would mask can hold a password that the parser
        does not find, and no part of it is given (qore#8959)
    */
    private:internal static string checkNoHiddenPassword(string location) {
        return get_masked_url(location) == location ? location : "<masked>";
    }

    #! Calls the code with the path of a local file location and masks the location in the error that it raises
    /** The error of a file that cannot be opened or read gives its path as is.  A path that the display rule of
        @ref Qore::get_masked_url() "get_masked_url()" would change can hold a password, as can a URL with a typo
        that has no scheme-shaped prefix, which is a local file path (see @ref filelocationhandler_schemes).  For
        such a location or path (after environment variable substitution), the error is rethrown with the location
        and the path replaced with \c "<masked>" wherever they occur in its description and in the strings of its
        argument (in lists and hashes too, keys included); the longer of the two is replaced first, so that one
        that holds the other is masked whole.  A string in which they cannot be replaced, such as a description
        whose bytes are not valid in its encoding, or in which they can still be found after the replacement, is
        replaced with \c "<masked>" as a whole; an argument that is not a string, a list or a hash (such as the
        error number of a file error) is kept (qore#9022).  A description in which neither is found as is is
        replaced with \c "<masked>" as a whole, as it can give them in a form that cannot be found, such as an
        escaped one or one relative to a base directory.

        A location or path that cannot be used as a file path, one with a NUL byte (as any location in UTF-16 has)
        or one that is not valid in its encoding, is refused with a \c LOCATION-ERROR exception that gives no part
        of it before any file is used: the file classes would give it in an escaped form, which cannot be masked.

        Every error is rethrown by one \c rethrow statement, masked or not: it keeps its code, its type (a system
        exception stays a system exception), its call stack and its chained exceptions, and its position and the
        rethrow entry added to its call stack are those of that statement, for the errors of every path alike.  If
        a chained exception gives the location or the path, the chain cannot be masked in place: the error is then
        raised as a new user exception at this position with its code and the masked description and argument,
        and without the chained exceptions.  The errors of other paths are rethrown with their values unchanged.

        For code that may not receive the values of the host (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()"),
        the error of a location whose environment variables were replaced gives the location as it was written, as
        @ref Util::get_expanded_path_error() "get_expanded_path_error()" makes it.

        @param location the location string without the scheme and options
        @param c the code to call with the path of the location, after environment variable substitution

        @return the value returned by \a c

        @since FileLocationHandler 3.0
    */
    private static auto callMasked(string location, code c) {
        AbstractFileLocationHandler::checkFilePath(location);
        string path = AbstractFileLocationHandler::callMaskedIntern(location, location,
            string sub (string loc) { return substitute_env_vars(loc); });
        AbstractFileLocationHandler::checkFilePath(path);
        return AbstractFileLocationHandler::callMaskedIntern(location, path, c);
    }

    #! Binds an expanded local path while keeping the masking of both the location and the path at open
    /** @param location the location string without the scheme and options
        @param open_file the code that opens the path
        @param check_policy whether the file-system policy in force must allow the path now
    */
    private static code<OutputStreamWrapper()> prepareMaskedOutput(string location, code open_file,
            bool check_policy) {
        string given = AbstractFileLocationHandler::callMasked(location, string sub (string p) { return p; });
        string path = absolute_path(given) || !given ? given : getcwd2() + DirSep + given;
        if (check_policy) {
            AbstractFileLocationHandler::callMaskedIntern(location, path, sub (string p) {
                check_output_file_policy(p);
            });
        }
        return OutputStreamWrapper sub () {
            return AbstractFileLocationHandler::callMaskedIntern(location, path, OutputStreamWrapper sub (string p) {
                return open_output_file(p, given, open_file);
            });
        };
    }

    #! Refuses a location or path that cannot be used as a file path: one with a NUL character or one that is not
    #! valid in its encoding
    /** The file classes would give such a path in an escaped form in their error, which cannot be masked, so it is
        refused before any file is used, with an error that gives no part of it (qore#9022)
    */
    private:internal static checkFilePath(string path) {
        if (!path.isEncodingValid()) {
            throw "LOCATION-ERROR", sprintf("file location \"<masked>\" cannot be used as a file path: it is not "
                "valid in its encoding (%y); the location is not given, as it can hold user information",
                path.encoding());
        }
        # the bytes of the path are searched, not its characters
        if (binary(path).find(<00>) >= 0) {
            throw "LOCATION-ERROR", "file location \"<masked>\" cannot be used as a file path: it contains a NUL "
                "byte; the location is not given, as it can hold user information";
        }
    }

    #! Calls the code with the path and masks the location and the path in the error that it raises; see
    #! callMasked()
    private:internal static auto callMaskedIntern(string location, string path, code c) {
        try {
            return c(path);
        } catch (hash<ExceptionInfo> ex) {
            list<string> hidden = AbstractFileLocationHandler::getHiddenTexts(location, path);
            # code that may not receive the values of the host gets the location as it was written, and nothing from
            # the description or the argument, which can hold the path with the values of environment variables
            if (*hash<auto> e = get_expanded_path_error(inlist(location, hidden) ? "<masked>" : location, path, ex)) {
                throw e.err, e.desc, e.arg;
            }
            auto desc = ex.desc;
            auto arg = ex.arg;
            if (hidden) {
                # a description that does not give the location or the path as is can give it in another form, such
                # as an escaped one or one relative to a base directory, which cannot be found: it is masked whole
                *string masked_desc = AbstractFileLocationHandler::maskValue(desc, hidden);
                desc = (masked_desc == desc) ? "<masked>" : masked_desc;
                arg = AbstractFileLocationHandler::maskValue(arg, hidden);
                if (AbstractFileLocationHandler::chainGives(ex.next, hidden)) {
                    throw ex.err, desc, arg;
                }
            }
            # one rethrow statement for masked and unmasked errors, so that they are given the same position
            rethrow ex.err, desc, arg;
        }
    }

    #! Returns the texts that callMasked() masks: those of the location and the path that may hold a password
    /** A text that mask_diagnostic_url() cannot check is masked too, and each text is checked in UTF-8 as well, so that
        a text in an encoding whose bytes are not those of its characters in UTF-8 (such as EBCDIC or UTF-16) is
        masked even if get_masked_url() read its bytes
    */
    private:internal static list<string> getHiddenTexts(string location, string path) {
        list<string> hidden = ();
        foreach string text in (location == path ? (location,) : (location, path)) {
            bool hide;
            try {
                # get_masked_url() reads a URL in any encoding as text; the check in UTF-8 is a defence in depth
                # (qore#9022)
                string utf8 = convert_encoding(text, "UTF-8");
                hide = get_masked_url(text) != text || get_masked_url(utf8) != utf8;
            } catch (hash<ExceptionInfo> ex) {
                # a fail-safe: get_masked_url() raises no error, and a location that the module can reach here can
                # be converted to UTF-8, as it is valid in its encoding
                hide = True;
            }
            if (hide) {
                push hidden, text;
            }
        }
        # the longer first, so that one that holds the other is masked whole
        if (hidden.size() > 1 && hidden[1].size() > hidden[0].size()) {
            hidden = (hidden[1], hidden[0]);
        }
        return hidden;
    }

    #! Returns a value with each of the texts replaced with \c "<masked>" in its strings; see callMasked()
    /** @param value the value to mask
        @param hidden the texts to mask, the longer first

        @return the value with the texts masked in its strings, the keys of its hashes included; a string in which
        they cannot be masked is \c "<masked>"; a value of another type is returned as is
    */
    private static auto maskValue(auto value, list<string> hidden) {
        switch (value.typeCode()) {
            case NT_STRING:
                return AbstractFileLocationHandler::maskString(value, hidden);
            case NT_LIST:
                return map AbstractFileLocationHandler::maskValue($1, hidden), value;
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (value.pairIterator()) {
                    rv{AbstractFileLocationHandler::maskString(i.key, hidden)} =
                        AbstractFileLocationHandler::maskValue(i.value, hidden);
                }
                return rv;
            }
        }
        return value;
    }

    #! Returns a string with each of the texts replaced with \c "<masked>", or \c "<masked>" if that fails
    /** The replacement fails for a string whose bytes are not valid in its encoding, and a text in another encoding
        can remain in the bytes of the result; neither is given
    */
    private:internal static string maskString(string str, list<string> hidden) {
        try {
            foreach string text in (hidden) {
                str = replace(str, text, "<masked>");
            }
            # the bytes of a text must not remain, in its own encoding or in that of the string
            foreach string text in (hidden) {
                if (bindex(str, text) >= 0 || bindex(str, convert_encoding(text, str.encoding())) >= 0) {
                    return "<masked>";
                }
            }
            return str;
        } catch (hash<ExceptionInfo> ex) {
            return "<masked>";
        }
    }

    #! Returns @ref True if a chained exception gives one of the texts in its description or its argument
    private:internal static bool chainGives(auto next, list<string> hidden) {
        while (next.typeCode() == NT_HASH) {
            if (AbstractFileLocationHandler::maskValue(next.desc, hidden) != next.desc
                    || AbstractFileLocationHandler::maskValue(next.arg, hidden) != next.arg) {
                return True;
            }
            next = next.next;
        }
        return False;
    }

    #! Returns an absolute \c file:// URI for a local path
    /** Relative paths are resolved against the current working directory, and \c "." and \c ".." segments are
        removed; symbolic links are not resolved, so relative references resolved against the URI behave as
        they would for the path as given.  Each path segment is percent-encoded.

        For code restricted from external information (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO"), which
        may not read the current working directory, a relative path is resolved against a virtual working directory
        instead: a directory of the root of the URI whose name (\c "qore-cwd-<token>-<n>", with a token of the
        process) stands for the current working directory, below as many virtual parent directories as the path
        names plus 8 more (at most 4096; a path that names more parent directories raises \c LOCATION-ERROR).
        Relative references resolved against such a URI behave as for the path as given, and
        @ref getPathFromFileUri() returns the relative path of the target; a reference that climbs above all virtual
        parent directories resolves to a path of the root.  The token is the same for all code of the process, so
        restricted code learns nothing of the host from it, but two restricted callers of one process can tell that
        they share the process (see @ref sandbox_ambient_host_data).

        @par Example:
        @code{.py}
string uri = AbstractFileLocationHandler::getFileUri("/var/data/my file#1.xml");
# uri: "file:///var/data/my%20file%231.xml"
        @endcode

        @param path the local path

        @return an absolute \c file:// URI for the path

        @since FileLocationHandler 3.0
    */
    static string getFileUri(string path) {
        string abs = normalize_dir(path);
        if (!absolute_path(abs)) {
            # a relative path for a caller that may not read the current working directory (qore#7586)
            abs = AbstractFileLocationHandler::getVirtualCwdPath(abs);
        }
        if (PlatformOS == "Windows") {
            abs =~ s/\\/\//g;
        }
        list<string> segments = ();
        foreach string segment in (abs.split("/")) {
            # keep a Windows drive letter as is
            segments += (!$# && segment =~ /^[A-Za-z]:$/) ? segment : encode_url(segment, True);
        }
        string rv = segments.join("/");
        return "file://" + (rv =~ /^\// ? "" : "/") + rv;
    }

    #! Returns the local path named by an absolute \c file:// URI
    /** This is the inverse of @ref getFileUri(): use it to read a resource whose URI was obtained by resolving a
        reference against a \c file://
        @ref FileLocationHandler::FileResourceInfo::effective_location "effective location", as the \c file:// scheme of this module takes a literal path rather than a
        percent-encoded URI.

        The URI must have one of the forms \c file:/path, \c file:///path, or \c file://localhost/path (RFC 8089);
        the scheme and \c localhost are compared case-insensitively.  Any fragment is removed, and the path is then
        percent-decoded once (\c "+" is not a space).  On Windows, the slash before a drive letter is removed.

        @par Example:
        @code{.py}
string path = AbstractFileLocationHandler::getPathFromFileUri("file:///var/data/my%20file%231.xml#part");
# path: "/var/data/my file#1.xml"
        @endcode

        @param uri the absolute \c file:// URI

        @return the local path named by the URI; for a path below the virtual working directory of
        @ref getFileUri() of this process, the relative path (ex: \c "./schema/b.yaml" or \c "../b.yaml")

        @throw LOCATION-ERROR the URI is not an absolute \c file URI of a supported form: it has another scheme, an
        authority other than \c localhost, a query (even an empty one), a relative path, a malformed
        percent-encoded octet, or an encoded NUL character; the message gives the URI as
        @ref Util::mask_diagnostic_url() "mask_diagnostic_url()" masks it, or \c "<masked>" if @ref Qore::parse_url()
        "parse_url()" refuses it

        @since FileLocationHandler 3.0
    */
    static string getPathFromFileUri(string uri) {
        *list<*string> parts = (uri =~ x/^[Ff][Ii][Ll][Ee]:(\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/s);
        if (!parts) {
            throw "LOCATION-ERROR", sprintf("%y is not a file URI", mask_diagnostic_url(uri));
        }
        if (exists parts[0] && parts[1].val() && parts[1].lwr() != "localhost") {
            # the authority is not given: it can hold user information
            throw "LOCATION-ERROR", sprintf("file URI %y names a host; only local files can be read",
                mask_diagnostic_url(uri));
        }
        if (exists parts[3]) {
            throw "LOCATION-ERROR", sprintf("file URI %y has a query, which cannot name a local file",
                mask_diagnostic_url(uri));
        }
        string path = parts[2] ?? "";
        if (path !~ /^\//) {
            throw "LOCATION-ERROR", sprintf("file URI %y does not have an absolute path", mask_diagnostic_url(uri));
        }
        if (path =~ /%(?![0-9A-Fa-f]{2})/) {
            throw "LOCATION-ERROR", sprintf("file URI %y has a malformed percent-encoded octet",
                mask_diagnostic_url(uri));
        }
        if (path =~ /%00/) {
            throw "LOCATION-ERROR", sprintf("file URI %y has an encoded NUL character", mask_diagnostic_url(uri));
        }
        path = decode_url(path);
        # a path below the virtual working directory of getFileUri() (qore#7586)
        if (*string rel = AbstractFileLocationHandler::getVirtualCwdRelativePath(path)) {
            return rel;
        }
        if (PlatformOS == "Windows" && path =~ /^\/[A-Za-z]:/) {
            path = path.substr(1);
        }
        return path;
    }

    #! Returns the name of a directory of the virtual working directory: the working directory for 0, its parents for
    #! higher levels
    private:internal static string getVirtualCwdName(int level) {
        return sprintf("qore-cwd-%s-%d", cwd_token, level);
    }

    #! Returns the absolute path below the virtual working directory for a normalized relative path (qore#7586)
    private:internal static string getVirtualCwdPath(string rel) {
        if (PlatformOS == "Windows") {
            rel =~ s/\\/\//g;
        }
        list<string> segs = select rel.split("/"), $1 != "" && $1 != ".";
        int up = 0;
        foreach string seg in (segs) {
            if (seg != "..") {
                break;
            }
            ++up;
        }
        if (up + VirtualCwdSlack > VirtualCwdMaxLevel) {
            # the path can hold a password: it is not given then (qore#9022)
            throw "LOCATION-ERROR", sprintf("relative path %y names more than %d parent directories",
                AbstractFileLocationHandler::checkNoHiddenPassword(rel), VirtualCwdMaxLevel - VirtualCwdSlack);
        }
        list<string> path = ();
        for (int level = up + VirtualCwdSlack; level >= 0; --level) {
            push path, AbstractFileLocationHandler::getVirtualCwdName(level);
        }
        foreach string seg in (segs) {
            if (seg == "..") {
                pop path;
            } else {
                push path, seg;
            }
        }
        return "/" + path.join("/");
    }

    #! Returns the relative path for a path below the virtual working directory, or @ref nothing for another path
    private:internal static *string getVirtualCwdRelativePath(string path) {
        list<string> segs = path.split("/");
        if (segs.size() < 2 || segs[0] !== "") {
            return;
        }
        *list<*string> m = (segs[1] =~ x/^qore-cwd-([a-z0-9]+)-([0-9]+)$/);
        if (!m || m[0] != cwd_token) {
            return;
        }
        # no more levels than getVirtualCwdPath() creates: a larger level is not a virtual working directory
        if (m[1].size() > 4 || m[1].toInt() > VirtualCwdMaxLevel) {
            return;
        }
        int level = m[1].toInt();
        int i = 2;
        while (level > 0 && i < segs.size() && segs[i] == AbstractFileLocationHandler::getVirtualCwdName(level - 1)) {
            --level;
            ++i;
        }
        list<string> rest = select segs[i..], $1 != "";
        string rv = strmul(".." + DirSep, level);
        if (rest) {
            return (level ? rv : "." + DirSep) + rest.join(DirSep);
        }
        if (!level) {
            return ".";
        }
        # without the trailing separator
        return rv.substr(0, -1);
    }

    #! Returns HTTP headers with lower-case names, each with the list of values received
    /** @param headers headers as returned by the HTTP client, with string values or lists of string values

        @return the headers with lower-case names; headers whose names differ only in case are merged in order

        @since FileLocationHandler 3.0
    */
    static hash<string, list<string>> getHeaderValues(*hash<auto> headers) {
        hash<string, list<string>> rv = {};
        foreach hash<auto> i in (headers.pairIterator()) {
            string name = i.key.lwr();
            list<string> values = i.value.typeCode() == NT_LIST
                ? (map $1.toString(), i.value)
                : (i.value.toString(),);
            if (rv{name}) {
                rv{name} += values;
            } else {
                rv{name} = values;
            }
        }
        return rv;
    }

    #! Sets the media type and character encoding of a resource from a \c Content-Type value
    /** @param info the resource information to update
        @param content_type the \c Content-Type value, if any

        @since FileLocationHandler 3.0
    */
    static setContentType(reference<hash<FileResourceInfo>> info, *string content_type) {
        if (!content_type.val()) {
            return;
        }
        list<string> params = content_type.split(";");
        string media_type = trim(params[0]).lwr();
        if (media_type.val()) {
            info.media_type = media_type;
        }
        for (int i = 1; i < params.size(); ++i) {
            *list<*string> kv = (params[i] =~ x/^\s*([^=\s]+)\s*=\s*(.*?)\s*$/s);
            if (!kv || kv[0].lwr() != "charset") {
                continue;
            }
            string charset = kv[1] ?? "";
            # a quoted-string value (RFC 9110 section 5.6.4)
            if (charset =~ /^".*"$/s) {
                charset = charset.substr(1, -1);
                charset =~ s/\\(.)/$1/g;
            }
            if (charset.val()) {
                info.charset = charset;
            }
            break;
        }
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the string of the file's contents, if it can be retrieved
    */
    private abstract string getTextFileImpl(string scheme, string location, *hash<auto> opts);

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved
    */
    private abstract binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts);

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data
    */
    private abstract Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts);

    #! Returns a string stream for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved
    */
    private abstract Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts);

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved
    */
    private abstract Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts);

    #! Returns @ref True if the data at the given location can be read only once
    /** This method returns @ref False; a handler whose locations can have such data overrides it

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return @ref True if the data can be read only once

        @since %FileLocationHandler 3.27
    */
    private bool isReadOnceImpl(string scheme, string location, *hash<auto> opts) {
        return False;
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options
    */
    private abstract writeFileImpl(string scheme, string location, data contents, *hash<auto> opts);

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object may be written in the background; to ensure that the data
          has been written to the target, call OutputStreamWrapper::waitForIo()
    */
    private abstract OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts);

    #! Gets supported read options
    /** @return supported read options
    */
    private abstract hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl();

    #! Gets supported write options
    /** @return supported write options
    */
    private abstract hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl();

    #! Returns @ref True if the handler validates location options itself
    /** The default implementation returns @ref False; override in handlers that must validate options after
        resolving the location

        @return @ref False in the base class

        @since FileLocationHandler 3.0
    */
    private bool selfValidatesOptionsImpl() {
        return False;
    }

    #! Returns @ref True if the handler is bound to an already-authenticated client
    /** The default implementation returns @ref False; override in handlers that can be bound to a client

        @return @ref False in the base class

        @since FileLocationHandler 3.0
    */
    private bool isBoundImpl() {
        return False;
    }
}

#! The main class
public class FileLocationHandler {
    private:internal {
        #! The location handler cache; scheme -> handler;
        /**
        */
        static hash<string, AbstractFileLocationHandler> cache = {};

        #! The location handler lock to ensure atomic operations
        static Mutex handler_lock();

        #! Set when every module of @ref env_handlers has been loaded or has failed with an error of its own
        static bool dynamic_init;

        #! The modules of @ref env_handlers "env_handlers": module -> the text of its error, an empty string if it is loaded, or nothing
        #! if it is not library code
        /** Each module is loaded once, as trusted code whichever caller needs it first; a load for which that caller has
            too little stack stores nothing, and the next caller loads the module again.  Other callers wait for a load;
            the lock of the handlers is not held, as the module takes it to register its handlers (qore#7002)
        */
        static LazySharedMap handler_modules(\FileLocationHandler::loadHandlerModule());

        #! The modules of @ref env_handlers that are not library code: module -> as in @ref handler_modules
        /** Only code that no sandbox governs loads them, with its own rights; protected by @ref handler_lock
        */
        static hash<string, string> other_modules = {};

        #! The modules of @ref other_modules that are being loaded: module -> the TIDs of the threads that load it
        /** Protected by @ref handler_lock
        */
        static hash<string, hash<string, bool>> other_loads = {};

        #! The modules whose errors have been reported; protected by @ref handler_lock
        static hash<string, bool> reported_modules = {};

        #! The modules reported as not loaded for restricted code; protected by @ref handler_lock
        static hash<string, bool> reported_refusals = {};

        #! The connection filter, if any; see setConnectionFilter()
        static *code<bool(string, bool)> connection_filter;

        #! QORE_FILE_LOCATION_HANDLERS and QORE_FILE_LOCATION_CONNECTIONS in the environment that the module's
        #! Program got, read when the module is loaded: the code that calls the module may not read it, and the
        #! initialization from them can run for any caller (qore#9153)
        static *string env_handlers = ENV.QORE_FILE_LOCATION_HANDLERS;
        static *string env_connections = ENV.QORE_FILE_LOCATION_CONNECTIONS;

        #! The connections allowed by the \c QORE_FILE_LOCATION_CONNECTIONS environment variable, if set
        /** Kept as data, not as a filter closure: a closure created for the caller that initializes it would record
            the sandbox of that caller (qore#8808)
        */
        static *hash<string, bool> env_allowed_connections;

        #! Flag for connection filter initialization from the environment
        static bool connection_filter_init;
    }

    #! Refuses a change of the process-wide handlers or connection filter to restricted code, and a value that
    #! records the provenance of a sandbox to code that a sandbox governs
    /** A handler that one restricted tenant registered would be given every caller's locations of its scheme with
        their options, and a connection filter that it set would decide the connections of every caller; modules
        register their handlers in their initialization, which no sandbox governs (qore#6747).  Code that a trusted
        (governed) sandbox governs registers only a handler or filter that records no sandbox provenance and runs no
        code of a sandboxed Program, which it creates in Qore::SandboxManager::callDetached(), as the sandbox's
        interrupts and limits would otherwise reach every caller (qore#7745); fails closed.

        @param what what is registered, for the error
        @param name the name registered, for the error
        @param value the handler or filter registered, or @ref nothing to clear it

        @throw FILE-LOCATION-REGISTRATION-DENIED the registration is refused
    */
    private:internal static checkRegistration(string what, string name, auto value) {
        # a value is checked and marked as registered: one that trusted sandboxed code created in
        # Qore::SandboxManager::callDetached() is accepted if it holds nothing that a sandbox governs (qore#6948)
        if (!(exists value
                ? SandboxManager::markProcessWideRegistrationOf("register a file location handler", value)
                : SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING))) {
            throw "FILE-LOCATION-REGISTRATION-DENIED", sprintf("code that is restricted or acts for restricted code "
                "cannot register the %s%s in the process-wide file location handler registry, nor code that a "
                "sandbox governs one that records the provenance of a sandbox or runs the code of a sandboxed Program",
                what, name.val() ? sprintf(" %y", name) : "");
        }
    }

    #! Initializes default handlers
    static init() [dom=PROCESS_CONTROL] {
        # register default handlers
        FileLocationHandler::registerHandler("conn", new FileLocationHandlerConnection());
        FileLocationHandler::registerHandler("connection", new FileLocationHandlerConnection());
        FileLocationHandler::registerHandler("data", new FileLocationHandlerData());
        FileLocationHandler::registerHandler("file", new FileLocationHandlerFile());
        FileLocationHandler::registerHandler("ftp", new FileLocationHandlerFtp());
        FileLocationHandler::registerHandler("ftps", new FileLocationHandlerFtp());
        FileLocationHandler::registerHandler("http", new FileLocationHandlerHttp());
        FileLocationHandler::registerHandler("https", new FileLocationHandlerHttp());
        FileLocationHandler::registerHandler("rest", new FileLocationHandlerRest());
        FileLocationHandler::registerHandler("rests", new FileLocationHandlerRest());
        FileLocationHandler::registerHandler("sftp", new FileLocationHandlerSftp());
    }

    #! Register a new location handler
    /** A registered handler serves all code in the process that uses locations of its scheme.  If it uses a client of
        its own, code that is restricted from the network can use that client through the handler too, unless the
        handler refuses such callers (see
        @ref FileLocationHandler::AbstractFileLocationHandler::getCallerDomains()
        "AbstractFileLocationHandler::getCallerDomains()").

        @param scheme the scheme for the location
        @param handler the handler for the location, must have the signature:
        @code{.py} data sub (string scheme, bool text, string location) {} @endcode

        @throw LOCATION-HANDLER-ERROR the given location handler scheme has already been registered
    */
    static registerHandler(string scheme, AbstractFileLocationHandler handler) [dom=PROCESS_CONTROL] {
        # only trusted code adds to the process-wide registry of handlers (qore#6747)
        FileLocationHandler::checkRegistration("location handler", scheme, handler);
        bool has_lock = handler_lock.lockOwner();
        if (!has_lock) {
            handler_lock.lock();
        }
        on_exit if (!has_lock) {
            handler_lock.unlock();
        }

        if (cache{scheme}) {
            throw "LOCATION-HANDLER-ERROR", sprintf("a location handler for scheme %y has already been registered",
                scheme);
        }

        cache{scheme} = handler;
    }

    #! Tries to register a new location handler; if the scheme is already registered, the method returns @ref False
    /** A registered handler serves all code in the process that uses locations of its scheme.  If it uses a client of
        its own, code that is restricted from the network can use that client through the handler too, unless the
        handler refuses such callers (see
        @ref FileLocationHandler::AbstractFileLocationHandler::getCallerDomains()
        "AbstractFileLocationHandler::getCallerDomains()").

        @param scheme the scheme for the location
        @param handler the handler for the location, must have the signature:

        @return @ref True if the handler was registered, @ref False if not (scheme already has a handler)

        @code{.py} data sub (string scheme, bool text, string location) {} @endcode
    */
    static bool tryRegisterHandler(string scheme, AbstractFileLocationHandler handler) [dom=PROCESS_CONTROL] {
        # only trusted code adds to the process-wide registry of handlers (qore#6747)
        FileLocationHandler::checkRegistration("location handler", scheme, handler);
        bool has_lock = handler_lock.lockOwner();
        if (!has_lock) {
            handler_lock.lock();
        }
        on_exit if (!has_lock) {
            handler_lock.unlock();
        }

        if (cache{scheme}) {
            return False;
        }

        cache{scheme} = handler;
        return True;
    }

    #! Retuns a list of supported schemes
    /** @return a list of supported schemes
    */
    static list<string> getSupportedSchemes() {
        FileLocationHandler::checkDynamicInit();
        return keys cache;
    }

    #! Returns True if the scheme is supported
    /** @param scheme the scheme to check

        @return True if the scheme is supported
    */
    static bool isSchemeSupported(string scheme) {
        FileLocationHandler::checkDynamicInit();
        return exists cache{scheme};
    }

    #! Returns False for a string that is the text of a document and cannot be a location
    /** For code that accepts the text of a document or its location in one string.  A string can be a location if
        - it begins with \c "data://": it can have line breaks, as its data can
        - it begins with another scheme and \c "://" and has no line break before other characters: line breaks at its
          end do not make it a text
        - it has no scheme (it is the path of a file), and has no line break anywhere and no byte order mark at its start

        The line breaks are the line feed, the carriage return and those that only some formats have, such as the line
        separator in YAML; a file whose name has one of these characters cannot be given in this way.  A string with
        bytes that are no characters in its encoding cannot be used as a location, so it cannot be one.

        Code that accepts both also has to recognize the texts of its own format that have one line, such as a JSON
        object.

        @par Example:
        @code{.py}
string text = FileLocationHandler::canBeLocation(str) && str !~ /^\s*{/
    ? FileLocationHandler::getTextFileFromLocation(str)
    : str;
        @endcode

        @param str the string to check

        @return @ref False if the string cannot be a location, @ref True if it can be one; no location is read, and
        the string is not checked in any other way

        @note
        - this decides how a string is read, not if it can be trusted: whoever gives the string can give a location of
          one line
        - @ref True does not mean that the string has one line or that it is short, and in both cases it can hold
          credentials: mask it before it is logged or given in an error
        - code that decides which locations it accepts has to check the options of a location as well: braces at the end
          of a string are options, also of a \c data:// location (see @ref filelocationhandler_options and
          @ref FileLocationHandler::get_location_options() "get_location_options()")

        @since %FileLocationHandler 3.13
    */
    static bool canBeLocation(string str) {
        # compared as bytes; the location is its own data
        if (str.startsWith("data://")) {
            return True;
        }
        try {
            if (str =~ /^[A-Za-z0-9_][A-Za-z0-9_+.-]*:\/\//) {
                return str =~ /^[^\r\n\x{85}\x{2028}\x{2029}]*+[\r\n]*+\z/;
            }
            # also the bytes of a byte order mark in UTF-8 that the encoding of the string has other characters for
            return str !~ /^(\x{feff}|\x{ef}\x{bb}\x{bf})|[\r\n\x{85}\x{2028}\x{2029}]/;
        } catch (hash<ExceptionInfo> ex) {
            # the location could not be read with these bytes either
            if (ex.err == "INVALID-ENCODING" || ex.err == "ENCODING-CONVERSION-ERROR") {
                return False;
            }
            rethrow;
        }
    }

    #! Returns the functional domains that the handler of a location uses for the code that calls it
    /** The handler of the location's scheme decides the domains with the location's options (see
        @ref FileLocationHandler::AbstractFileLocationHandler::getCallerDomains() "AbstractFileLocationHandler::getCallerDomains()");
        checkCallerLocation() refuses a caller restricted from any of them.

        @param location the location, as given to the read or write methods
        @param read @ref True if the location is read, @ref False if it is written (for the check of its options)
        @param opts options for the location's handler that are given with the location, such as the
        \c read_options of getResourceFromLocation(); they take precedence over the options in the location string

        @return the @ref Qore::functional_domain_constants "functional domains" of the location, as a bitmask of
        \c DOM_* constants

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option

        @since %FileLocationHandler 3.0
    */
    static int getLocationCallerDomains(string location, bool read = True, *hash<auto> opts) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, read, opts);
        return info.handler.getCallerDomains(info.scheme, info.opts);
    }

    #! Refuses a location that the calling code gives if that code is restricted from a functional domain of its handler
    /** Library code that reads or writes a location that its caller gives (for example a field of a data provider
        action's request) calls this method before it uses the location and before any other operation for the
        request.

        The handler of the location's scheme decides the domains (see
        @ref FileLocationHandler::AbstractFileLocationHandler::getCallerDomains() "AbstractFileLocationHandler::getCallerDomains()"),
        as for the read and write methods, which refuse a calling code that is restricted from them themselves; the
        calling code is judged here as by @ref Qore::SandboxManager::isLentToRestricted()
        "SandboxManager::isLentToRestricted()", however: in a method of an object that the host lent to restricted code
        (see @ref sandbox_lent_objects), which lends the file system and the network to the code that it calls, the code
        that the object was lent to counts, as the location is that code's input, whoever created the object.

        The read and write methods judge only the code that calls them (as by
        @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()"), so that an object that
        the host creates with a location of its own and lends keeps reading it for the code that it is lent to: in a
        method of a lent object they do not refuse a location that the borrower gave, which a borrower restricted from
        the network or the file system could otherwise have the object read or write for it (an \c http, \c rest or
        \c sftp location, a local file named in an option such as \c ssl_cert_path, or a \c proxy added to a
        \c conn location).  Library code whose objects
        the host can lend must therefore call this method for every location that its caller gives, and only for those
        (not for the locations that the object was created with).

        A @ref Qore::SandboxManager "SandboxManager" policy that governs the calling code is not checked here: it
        applies when the location is used, also when a lent object uses a location that the host configured it with
        (a host whose sandboxed tenants use such an object allows the location in the sandbox).

        @param location the location, as given to the read or write methods
        @param read @ref True if the location is read, @ref False if it is written (for the check of its options)
        @param opts options for the location's handler that are given with the location, such as the
        \c read_options of getResourceFromLocation(); they take precedence over the options in the location string,
        so options that the caller gives must be checked with it

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option
        @throw PERMISSION-DENIED the calling code (or the code that a lent object was lent to) is restricted from a
        functional domain of the location's handler

        @par Example:
        @code{.py}
FileLocationHandler::checkCallerLocation(req.location);
binary data = FileLocationHandler::getBinaryFileFromLocation(req.location);
        @endcode

        @since %FileLocationHandler 3.0
    */
    static checkCallerLocation(string location, bool read = True, *hash<auto> opts) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, read, opts);
        int dom = info.handler.getCallerDomains(info.scheme, info.opts);
        if (!dom || !SandboxManager::isLentToRestricted(dom)) {
            return;
        }
        # the names of the domains that the caller is restricted from
        list<string> denied = get_denied_domain_names(dom, True);
        throw "PERMISSION-DENIED", sprintf("the calling code may not use this %y location, as it is restricted from "
            "the %s functional domain%s", info.scheme, denied.join(" and "), denied.size() > 1 ? "s" : "");
    }

    #! Returns string data for the given file location
    /** @param location the location of the file data

        @return the resource data as a string

        @throw LOCATION-ERROR the location string cannotbe parsed; unknown location scheme; invalid location option

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static string getTextFileFromLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.getTextFile(info.scheme, info.location, info.opts);
    }

    #! Returns binary data for the given file location
    /** @param location the location of the file data

        @return the resource data as a binary value

        @throw LOCATION-ERROR the location string cannotbe parsed; unknown location scheme; invalid location option

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static binary getBinaryFileFromLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.getBinaryFile(info.scheme, info.location, info.opts);
    }

    #! Returns the file data from the given location
    /** @param text a flag if the data should be returned as text or not
        @param location the location string

        @throw LOCATION-ERROR invalid location or empty location string

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static data getFileFromLocation(bool text, string location) {
        return text
            ? FileLocationHandler::getTextFileFromLocation(location)
            : FileLocationHandler::getBinaryFileFromLocation(location);
    }

    #! Returns a non-blocking I/O poller object to retrieve a binary file from the given location
    /** @param location the location string

        @throw LOCATION-ERROR invalid location or empty location string

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static Qore::AbstractPollOperation getIoPollerForLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.getIoPollerForLocation(info.scheme, info.location, info.opts);
    }

    #! Returns a resource and its metadata from the given location
    /** @par Example:
        @code{.py}
hash<FileResourceResult> res = FileLocationHandler::getResourceFromLocation("https://example.com/svc?wsdl");
# resolve relative references in the document against the URI the data actually came from
string base = res.info.effective_location ?? res.info.requested_location;
        @endcode

        @param location the location of the resource; options can be given in the location string as for the other
        methods in this class
        @param read_options read options for the location's handler; these are validated like options given in the
        location string and take precedence over them

        @return the resource's data and metadata; see @ref filelocationhandler_resources

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option

        @note This method can throw any exception raised by the location's handler when retrieving the data

        @since FileLocationHandler 3.0

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, with the
        read options that the caller gives, as this method does not refuse the code that a lent object was lent to
    */
    static hash<FileResourceResult> getResourceFromLocation(string location, *hash<auto> read_options) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True, read_options);
        hash<FileResourceResult> rv = info.handler.getResource(info.scheme, info.location, info.opts);
        # a location given without a scheme is reported as given
        if (!info.scheme_given) {
            rv.info.requested_location = info.location;
        }
        return rv;
    }

    #! Returns string data and the way that it came from the given location
    /** The text is that of @ref getTextFileFromLocation() for the same location, read with one request

        @par Example:
        @code{.py}
hash<FileTextResult> res = FileLocationHandler::getTextResourceFromLocation("https://example.com/schema.yaml");
# the last URL after any redirects
*string url = res.effective_location;
        @endcode

        @param location the location of the text; options can be given in the location string as for the other
        methods in this class
        @param read_options read options for the location's handler; these are validated like options given in the
        location string and take precedence over them

        @return the text and the way that it came; an address can hold a login or a token, for example in its query,
        so do not put one into an error or a log

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option

        @note This method can throw any exception raised by the location's handler when retrieving the data

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, with the
        read options that the caller gives, as this method does not refuse the code that a lent object was lent to

        @since FileLocationHandler 3.11
    */
    static hash<FileTextResult> getTextResourceFromLocation(string location, *hash<auto> read_options) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True, read_options);
        hash<FileTextResult> rv = info.handler.getTextResource(info.scheme, info.location, info.opts);
        # a location given without a scheme is reported as given
        if (!info.scheme_given) {
            rv.requested_location = info.location;
        }
        return rv;
    }

    #! Returns @ref True if an answer came over HTTPS all the way: from the first address through each redirect
    /** Code that keeps what it read for other callers uses this to keep only an answer whose way TLS protected: with
        one HTTP address on the way, also if it is the first one, or if the last address is an HTTPS address again,
        anybody in the network can have given the answer.  Whether the servers were verified is decided by the options
        of the request, which apply to each server on the way.

        @par Example:
        @code{.py}
hash<FileTextResult> res = FileLocationHandler::getTextResourceFromLocation(location);
if (FileLocationHandler::isHttpsOnly(res.effective_location, res.redirects)) {
    cache{location} = res.text;
}
        @endcode

        @param effective_url the last address, such as FileTextResult::effective_location or the \c effective_url of a
        response of \c RestClientIo or \c HttpClientIo
        @param redirects the redirects followed, each a hash with the keys \c request_url and \c target_url, such as
        FileTextResult::redirects or the \c redirects of a response of \c RestClientIo or \c HttpClientIo

        @return @ref True if every address is an HTTPS URL; @ref False if not, or if the last address is not known

        @since FileLocationHandler 3.11
    */
    static bool isHttpsOnly(*string effective_url, *list<auto> redirects) {
        return effective_url =~ /^https:/i
            && !(map True, redirects, $1.request_url !~ /^https:/i || $1.target_url !~ /^https:/i);
    }

    #! Returns a non-blocking I/O poller to retrieve a resource and its metadata from the given location
    /** No I/O is performed until the poller is driven; see @ref filelocationhandler_nonblocking.  The poller's
        output is the same as the return value of @ref getResourceFromLocation(), and it raises the same errors.

        @par Example:
        @code{.py}
AbstractPollOperation<hash<FileResourceResult>> op =
    FileLocationHandler::getResourcePollerForLocation("https://example.com/svc?wsdl");
while (!op.goalReached()) {
    *hash<SocketPollInfo> info = op.continuePoll();
    if (!info) {
        break;
    }
    Socket::poll((info,), 30s);
}
hash<FileResourceResult> res = op.getOutput();
        @endcode

        @param location the location of the resource; options can be given in the location string as for the other
        methods in this class
        @param read_options read options for the location's handler; these are validated like options given in the
        location string and take precedence over them

        @return an I/O poller whose output is the resource's data and metadata

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option
        @throw UNIMPLEMENTED the location's handler does not support non-blocking reads

        @since FileLocationHandler 3.0

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, with the
        read options that the caller gives, as this method does not refuse the code that a lent object was lent to
    */
    static Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerForLocation(string location,
            *hash<auto> read_options) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True, read_options);
        AbstractPollOperation<hash<FileResourceResult>> op = info.handler.getResourcePoller(info.scheme,
            info.location, info.opts);
        if (info.scheme_given) {
            return op;
        }
        # a location given without a scheme is reported as given
        string requested_location = info.location;
        return new FileResourcePollOperation(op, hash<FileResourceResult> sub (auto output) {
            hash<FileResourceResult> rv = output;
            rv.info.requested_location = requested_location;
            return rv;
        });
    }

    #! Returns a string stream for the file's data at the given location
    /** @param location the location of the file data

        @return a stream reader for the file's data

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static Qore::StreamReader getStreamReaderFromLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.getStreamReader(info.scheme, info.location, info.opts);
    }

    #! Returns an input stream for file data at the given location
    /** @param location the location of the file data

        @return an input stream for the file's data

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static Qore::InputStream getBinaryStreamFromLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.getBinaryStream(info.scheme, info.location, info.opts);
    }

    #! Returns @ref True if the data at the given location can be read only once
    /** This is the case for a local file that is neither a regular file nor a directory, such as a named pipe: opening
        it again waits for another writer, and the data written to a stream that was closed are lost.  Code that opens
        a location to check it and reads it later keeps the stream of such a location; it calls this method after it
        has opened the location.

        @param location the location of the file data

        @return @ref True if the data can be read only once; @ref False also if a local file does not exist

        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to

        @since %FileLocationHandler 3.27
    */
    static bool isReadOnceLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, True);
        return info.handler.isReadOnce(info.scheme, info.location, info.opts);
    }

    #! Writes data to a file at the given location
    /** @param location the location of the file data
        @param contents the file contents to write to the location

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static writeFileToLocation(string location, data contents) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, False);
        info.handler.writeFile(info.scheme, info.location, contents, info.opts);
    }

    #! Returns an output stream for writing data to the given location
    /** @param location the location of the file data

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object may be written in the background; to ensure that the data has
          been written to the target, call OutputStreamWrapper::waitForIo()

        @note Library code that uses a location that its caller gives calls checkCallerLocation() first, as this
        method does not refuse the code that a lent object was lent to
    */
    static OutputStreamWrapper getOutputStreamForLocation(string location) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, False);
        return info.handler.getOutputStream(info.scheme, info.location, info.opts);
    }

    #! Checks output options and the creator's access now and returns code to open that destination later
    /** Local environment variables and relative paths are resolved once, before the provider can be lent.

        The code that is returned gives no more access than getOutputStreamForLocation(): the caller of this method is
        checked as there, and the policies of the sandboxes that govern the caller of this method and the code that
        opens the destination apply when it is opened.

        The open reads the location, and the code of modules reads every URL that it reads for it (such as the URL
        of a proxy or of the connection of a \c conn:// location), in the stricter of the
        @ref url_parse_modes "URL parse mode" of the caller of this method and the mode of the code that opens the
        destination (see @ref Qore::call_with_url_parse_mode_floor() "call_with_url_parse_mode_floor()"), also when it
        is opened again or by a destructor, and also where a location handler of this module reads it in a background
        thread.  The code of another %Program that the open calls, such as a location handler or a connection provider
        that it registered, reads URLs in the mode of that %Program.  A location handler of another module that writes
        in a background thread records the mode of its caller with @ref Qore::get_url_parse_mode() "get_url_parse_mode()"
        before it starts the thread and writes there under
        @ref Qore::call_with_url_parse_mode_floor() "call_with_url_parse_mode_floor()" with it, as a floor does not pass
        to a new thread.

        @param location the location to write
        @param local if given, it is set to whether the location is a local file; the file-system policy in force must
        then allow such a file already now, and the parse options of the code that opens the destination are not
        checked again, as those of the caller of this method have been checked

        @return code that opens the location when it is called, as getOutputStreamForLocation() does

        @throw FILESYSTEM-ACCESS-DENIED \a local was given, and the policy in force does not allow the local file
        @throw LOCATION-ERROR the location string cannot be parsed; unknown location scheme; invalid location option
        @throw PERMISSION-DENIED the calling code is restricted from a functional domain of the location's handler

        @note This method is for library code that implements write providers; see
        @ref FileLocationHandler::ProviderOutputStream "ProviderOutputStream". Library code that uses a location that
        its caller gives calls checkCallerLocation() first, as this method does not refuse the code that a lent object
        was lent to

        @since FileLocationHandler 3.6
    */
    static code<OutputStreamWrapper()> prepareOutputStreamForLocation(string location, *reference<bool> local) {
        hash<InternalLocationInfo> info = FileLocationHandler::getInfo(location, False);
        bool is_local = info.handler instanceof FileLocationHandlerFile;
        bool check_policy = exists local;
        if (check_policy) {
            local = is_local;
        }
        if (is_local) {
            return cast<FileLocationHandlerFile>(info.handler).prepareFileOutput(info.location, info.opts,
                check_policy);
        }
        int domains = info.handler.getCallerDomains(info.scheme, info.opts);
        check_creator_domain_access(domains, "the output location");
        # the URL parse mode of the creator: the open reads the location and everything that it reads for it, such as
        # a proxy or the target of a connection, in the stricter of this mode and the mode of the code that opens it
        UrlParseMode creator_mode = get_url_parse_mode();
        return OutputStreamWrapper sub () {
            return call_with_url_parse_mode_floor(creator_mode, OutputStreamWrapper sub () {
                *FileLocationCallerExemption exemption;
                if (check_policy && domains) {
                    exemption = new FileLocationCallerExemption(info.handler, info.scheme, domains);
                }
                return info.handler.getOutputStream(info.scheme, info.location, info.opts);
            });
        };
    }

    #! Refuses a reference to an environment variable in a local file path for code that gets no values
    /** An object that keeps a location that its creator gives and reads it later calls this method when it is
        created, so that code that a restricting sandbox governs gets the error at once and cannot have another caller
        replace the reference (see @ref util_env_subst_callers "substitute_env_vars()"). The references are replaced
        when the location is read, for the code that reads it.

        @param location the location string; nothing is done for a location with another scheme than \c file, and
        references in the options of the location (<tt>{...}</tt>) are checked when the location is read

        @throw ENV-SUBSTITUTION-ERROR a restricting sandbox governs the calling code and the path has a reference to an
        environment variable

        @par Example:
        @code{.py}
FileLocationHandler::checkEnvironmentReferences(opts.path);
        @endcode

        @since %FileLocationHandler 3.30
    */
    static checkEnvironmentReferences(string location) {
        if (location.find("$") < 0 || env_vars_allowed()) {
            return;
        }
        *string scheme = (location =~ x/^([A-Za-z0-9_][A-Za-z0-9_+.-]*):\/\//)[0];
        if (exists scheme && scheme != "file") {
            return;
        }
        # the options are taken from the location as getOptions() does it
        string opts = (location =~ x/((?:{).*(?:})\n?)\z/)[0] ?? "";
        try {
            substitute_env_vars(location.substr(0, location.length() - opts.length()));
        } catch (hash<ExceptionInfo> ex) {
            # a reference can be a part of a password in the location
            if (get_masked_url(location) != location) {
                rethrow ex.err, "<masked>";
            }
            rethrow;
        }
    }

    #! Returns a list of all handler names
    /** @return a list of all handler names

        @since v2.2.1
    */
    static list<string> getHandlerNames() {
        return keys cache;
    }

    #! Returns info about all cached handlers
    /** @param write if information for write handler options should be returned (default: return read handler
        options)

        @return a hash keyed by scheme with handler information for each scheme

        @since v2.2.1
    */
    static hash<string, hash<FileHandlerInfo>> getHandlers(*bool write) {
        return map {
            $1.key: <FileHandlerInfo>{
                "scheme": $1.key,
                "read_options": $1.value.getReadOptions(),
                "write_options": $1.value.getWriteOptions(),
            }
        }, cache.pairIterator();
    }

    #! Returns info about the location handler for he given scheme
    /** @param scheme the scheme to provide info for

        @throw SCHEME-ERROR unsupported or invalid scheme

        @since v2.2.1
    */
    static hash<FileHandlerInfo> getHandlerInfo(string scheme) {
        *AbstractFileLocationHandler handler = cache{scheme};
        if (!handler) {
            # the scheme is named only if it is a valid URL scheme (qore#9022)
            throw "SCHEME-ERROR", sprintf("unknown location scheme %y; known location schemes: %y",
                get_masked_url_scheme(scheme), keys cache);
        }
        return <FileHandlerInfo>{
            "scheme": scheme,
            "read_options": handler.getReadOptions(),
            "write_options": handler.getWriteOptions(),
        };
    }

    # process-wide registry getter (qore#8245)
    #! Returns the location handler registered for the given scheme
    /** @param scheme the scheme to return the handler for

        @return the location handler registered for the given scheme

        @throw SCHEME-ERROR unsupported or invalid scheme

        @note
        - Primarily for handlers that delegate to another scheme's handler; see
          @ref FileLocationHandler::FileLocationHandlerConnection "FileLocationHandlerConnection"
        - The read and write methods of the handler check and normalize their options as those of a location
          string, with @ref FileLocationHandler::FileLocationHandler::checkOptions() "checkOptions()" (a \c bool
          option takes only a boolean value, see @ref filelocationhandler_bool_options, and an \c int option only an
          integer, see @ref filelocationhandler_option_defaults), but do not refuse options that the handler does not
          support and do not add the default values that the handler declares

        @since FileLocationHandler 3.0
    */
    static AbstractFileLocationHandler getHandler(string scheme) {
        FileLocationHandler::checkDynamicInit();
        *AbstractFileLocationHandler handler = cache{scheme};
        if (!handler) {
            # the scheme is named only if it is a valid URL scheme (qore#9022)
            throw "SCHEME-ERROR", sprintf("unknown location scheme %y; known location schemes: %y",
                get_masked_url_scheme(scheme), keys cache);
        }
        return handler;
    }

    #! Returns a file location handler bound to an already-authenticated HTTP client
    /** The returned handler treats a location as a URI path on the client's target rather than as a URL, and
        neither changes nor closes the client; as with a URL, any fragment of the location (the text from a raw
        \c "#") is not sent to the server.  Intended for
        \c ConnectionProvider::AbstractConnection::getFileLocationHandler() implementations, so that a connection
        supplies a native file location handler without reimplementing the transport.

        Requests are made with the \c HttpClientIo module; see @ref filelocationhandler_http.

        @param client the client to bind: a @ref Qore::HTTPClient "HTTPClient" (or a subclass), whose configuration
        (URL and credentials, timeouts, protocol version, proxy, TLS settings, default headers, redirect and error
        handling) is used for requests made with a new \c HttpClientIo::HttpClientConnectionManager, or an
        \c HttpClientIo::HttpClientConnectionManager, which is used for requests with \a url
        @param url the target URL for a connection manager; required for a connection manager and ignored
        otherwise; any user information is sent with HTTP basic authentication
        @param opts request options for a connection manager: \c headers (default request headers),
        \c error_passthru, \c redirect_passthru, \c max_redirects, \c timeout (in milliseconds), and
        \c encoding_passthru

        @return a file location handler bound to \a client

        @throw LOCATION-ERROR \a client is not supported, no URL was given for a connection manager, an unsupported
        request option was given, or a \c bool request option is not a boolean value (see
        @ref filelocationhandler_bool_options)

        @note
        - The client is shared with everything else using the connection, so the handler sends any request headers
          per request rather than changing the client's own defaults
        - The \c headers option of a location cannot give a header that names the target, carries credentials,
          names the client's address, frames the message, applies to the connection, routes it through proxies
          or overrides the request method, nor a header name that is not an HTTP token; such a location raises
          \c LOCATION-ERROR (see @ref filelocationhandler_conn_fixed for the headers;
          <a href="https://github.com/qoretechnologies/qore/issues/8931">issue 8931</a>)

        @since FileLocationHandler 3.0
    */
    static AbstractFileLocationHandler getHttpHandlerForClient(object client, *string url, *hash<auto> opts) {
        return new FileLocationHandlerHttp(client, url, opts);
    }

    #! Returns a file location handler bound to an already-authenticated REST client
    /** As @ref getHttpHandlerForClient(), but driving the client's asynchronous request API, so that the client's
        authentication, token refresh, and connection pooling apply to every request.

        @param client the client to bind: a \c RestClientIo::RestClientIo object (or a subclass), or a synchronous
        \c RestClient::RestClient object, in which case requests are made with a \c RestClientIo::RestClientIo
        object created with its constructor options and connection path; the operations of a handler bound to
        another kind of object raise \c UNIMPLEMENTED

        @return a file location handler bound to \a client

        @note The \c headers option of a location cannot give a header that names the target or carries credentials,
        as for @ref getHttpHandlerForClient() (<a href="https://github.com/qoretechnologies/qore/issues/8931">issue
        8931</a>)

        @since FileLocationHandler 3.0
    */
    static AbstractFileLocationHandler getRestHandlerForClient(object client) {
        return new FileLocationHandlerRest(client);
    }

    #! Validates and normalizes location options for the given handler
    /** Performs the unknown-option check (optionally), converts option values to their declared types, applies
        default values (optionally), and enforces required options.

        @param location the location string with any option string already removed; used in error messages only
        @param handler the handler whose option declarations will be used
        @param opts0 the options parsed from the location string, if any
        @param read @ref True for read options, @ref False for write options
        @param validate_unknown if @ref True then unknown options cause an exception to be thrown
        @param apply_defaults if @ref True then an option that is left out takes its declared default value; the read
        and write methods of a handler called without a location string give @ref False, so that only the options that
        the caller gives are passed on (a declared default, such as the \c http_version of a \c rest location, could
        conflict with another option of the caller, such as \c protocol)

        @return the normalized options

        An option of type \c bool accepts a \c bool, an \c int (converted with @ref Qore::boolean() "boolean()") or a
        string, which is converted with @ref Util::parse_boolean_strict() "parse_boolean_strict()"; a string that is
        not a boolean value, including an empty or whitespace-only string, and a value of any other type (such as a
        list, a hash, a float, a binary, a date or @ref NULL) raise \c LOCATION-ERROR, which names the option and the
        type but not the value

        Unlike a \c bool connection option of the ConnectionProvider module, which refuses an \c int, a \c bool
        location option accepts an \c int, as \c 1 and \c 0 are integers in the options of a location string (see
        @ref filelocationhandler_options);
        @ref NULL is a value of another type and raises, while an option that is left out takes its default value

        The error for unsupported options names an option given as a key of a hash of options if it has the form of
        an option name (a letter or \c "_" followed by letters, digits, \c "_" and \c "-"), and gives \c "<masked>"
        for any other; an option string of a location that is not a hash (a single word, bare or quoted) is taken
        as the name of a flag, which is set to @ref True if the handler supports it and is otherwise given as
        \c "<masked>", as it can be text that holds credentials; no error gives an option value or an option string
        that cannot be parsed

        @throw LOCATION-ERROR unsupported option (only if \a validate_unknown is @ref True); missing required option;
        a \c bool option given a string that is not a boolean value or a value that is neither a \c bool, an \c int
        nor a string; an \c int option given a string that is not an integer in decimal notation or a value that is
        neither an \c int nor a string (see @ref filelocationhandler_option_defaults)

        @since FileLocationHandler 3.0
    */
    static *hash<auto> checkOptions(string location, AbstractFileLocationHandler handler, *hash<auto> opts0,
            bool read, bool validate_unknown = True, bool apply_defaults = True) {
        # a caller's literal may be narrowed (e.g. hash<string, string>), and adding a default value or converting
        # an option value to its declared type would throw
        *hash<auto!> opts = opts0;
        *hash<string, hash<FileHandlerOptionInfo>> handler_opts = read
            ? handler.getReadOptions()
            : handler.getWriteOptions();

        # the option that an option string that is not a hash gives is a flag if the handler supports it; if not, it
        # stays marked, so that it is named in no error, also when it is passed on to a target handler that checks
        # the options itself (qore#8827)
        foreach string key in (keys opts) {
            if (handler_opts{key} && opts{key} instanceof hash<FileLocationWordOption>) {
                opts{key} = True;
            }
        }

        # check for unknown options
        if (validate_unknown && opts && (*hash<auto> erropts = opts - (keys handler_opts))) {
            # an option from an option string that is not a hash can be text that holds credentials, and so can a
            # key that is not of the form of an option name: neither is named (qore#8827)
            list<string> names = map (erropts{$1} instanceof hash<FileLocationWordOption>
                || $1 !~ /^[A-Za-z_][A-Za-z0-9_-]*$/) ? "<masked>" : $1, keys erropts;
            throw "LOCATION-ERROR", sprintf("file location %y has unsupported %s option(s): %y; supported "
                "options: %y", mask_diagnostic_url(location), read ? "read" : "write", names, keys handler_opts);
        }

        # check for required and default option values; fix types
        foreach hash<auto> i in (handler_opts.pairIterator()) {
            if (exists opts{i.key}) {
                switch (i.value.type) {
                    case "int":
                        # a strict conversion: a lax one took "0660" as decimal 660 and a hash as 0 (qore#8909)
                        opts{i.key} = location_int_option(location, i.key, opts{i.key}, i.key == "file_permissions");
                        break;
                    case "bool":
                        # the rule of the read and write methods of the handlers too (qore#8857, qore#8897,
                        # qore#8909)
                        opts{i.key} = location_bool_option(location, i.key, opts{i.key});
                        break;
                }
            } else {
                if (exists i.value.default_value) {
                    if (apply_defaults) {
                        opts{i.key} = i.value.default_value;
                    }
                } else if (i.value.required) {
                    throw "LOCATION-ERROR", sprintf("file location %y is missing required option %y",
                        mask_diagnostic_url(location), i.key);
                }
            }
        }

        return opts;
    }

    #! Sets a filter determining which connections may be used in \c "conn://" locations
    /** @param filter a closure or call reference taking the connection name and a boolean write flag and returning
        @ref True if the connection may be used; pass @ref nothing to remove any filter

        Named-connection locations widen what a location string can reach; location strings are frequently derived
        from user or partner data.  Applications that accept untrusted location strings should set a filter here.

        If this method has not been called, the \c QORE_FILE_LOCATION_CONNECTIONS environment variable is used
        instead; when set, it provides a list of allowed connection names separated by @ref Qore::PathSep "PathSep"
        characters, without the whitespace around each name.  If neither is set, all connections are allowed.  A
        filter set or removed with this method replaces the list of the environment variable for good: after the
        filter is removed (with @ref nothing), all connections are allowed.

        @since FileLocationHandler 3.0
    */
    static setConnectionFilter(*code<bool(string, bool)> filter) [dom=PROCESS_CONTROL] {
        # the filter is process-wide: only trusted code sets it (qore#6747)
        FileLocationHandler::checkRegistration("connection filter", "", filter);
        handler_lock.lock();
        on_exit handler_lock.unlock();

        connection_filter = filter;
        # a filter set in code supersedes the environment variable
        connection_filter_init = True;
        remove env_allowed_connections;
    }

    # process-wide registry getter (qore#8245)
    #! Returns the current connection filter, if any
    /** @return the current connection filter, if any; for the \c QORE_FILE_LOCATION_CONNECTIONS environment
        variable, a new filter that allows the connections it lists; @ref nothing for code that a sandbox governs,
        also a trusted (governed) sandbox, for restricted code or code that acts for it, and for code restricted
        from process control (@ref Qore::PO_NO_PROCESS_CONTROL "PO_NO_PROCESS_CONTROL"), which cannot set the
        filter either: the filter is the code of the Program that set it, which runs with that Program's access (see
        @ref sandbox_process_wide_registries)

        @since FileLocationHandler 3.0
    */
    static *code<bool(string, bool)> getConnectionFilter() {
        # the filter is not handed to code that a sandbox governs, that is restricted or that may not set it
        # (qore#8802)
        if (!SandboxManager::isProcessWideRegistrationAllowed() || SandboxManager::isRestricted()
            || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            return;
        }
        handler_lock.lock();
        on_exit handler_lock.unlock();

        FileLocationHandler::checkConnectionFilterInit();
        if (exists env_allowed_connections) {
            return FileLocationHandler::getEnvironmentFilter(env_allowed_connections);
        }
        return connection_filter;
    }

    #! Returns @ref True if the given connection may be used in a file location
    /** @param name the connection name
        @param write @ref True for write access, @ref False for read access

        @return @ref True if the given connection may be used in a file location

        @since FileLocationHandler 3.0
    */
    static bool connectionAllowed(string name, bool write) {
        *code<bool(string, bool)> filter;
        {
            handler_lock.lock();
            on_exit handler_lock.unlock();

            FileLocationHandler::checkConnectionFilterInit();
            # a list with no names allows no connection
            if (exists env_allowed_connections) {
                return env_allowed_connections{name} ?? False;
            }
            filter = connection_filter;
        }
        # NOTE: the filter is called outside the lock; it is user code and may do I/O or call back into this class
        return filter ? filter(name, write) : True;
    }

    #! Initializes the connection filter from the environment; must be called with the handler lock held
    private static checkConnectionFilterInit() {
        if (connection_filter_init) {
            return;
        }
        *string allowed = env_connections;
        if (!allowed.val()) {
            connection_filter_init = True;
            return;
        }

        # the list is data: no code is created for the caller that initializes it, which can be code that a sandbox
        # governs (qore#8808)
        # names are trimmed: a blank entry names no connection
        env_allowed_connections = map {$1: True}, (map trim($1), allowed.split(PathSep)), $1.val();
        # set last: until the list is there, the next caller initializes it
        connection_filter_init = True;
    }

    #! Returns a filter that allows the given connections, for the caller of getConnectionFilter()
    private static code<bool(string, bool)> getEnvironmentFilter(hash<string, bool> allowed) {
        return bool sub (string name, bool write) {
            return allowed{name} ?? False;
        };
    }

    #! Returns info about the requested location
    /** @param location the location string
        @param read if the location is meant for reading
        @param extra_opts options that are merged with any options in the location string and take precedence
        over them

        @throw LOCATION-ERROR unsupported or invalid location
    */
    private static hash<InternalLocationInfo> getInfo(string location, bool read, *hash<auto> extra_opts) {
        if (!location.val()) {
            throw "LOCATION-ERROR", "invalid empty location string";
        }

        # a location of URL form, with a scheme-shaped prefix (the characters of a URL scheme, also '_' and a digit
        # first) followed by "://", is read by the handler of its scheme; a location with a prefix that has no handler
        # is refused, and not opened as a local file, whose error would give the location with any user information
        # in it (qore#9022); see @ref filelocationhandler_schemes
        *string scheme = (location =~ x/^([A-Za-z0-9_][A-Za-z0-9_+.-]*):\/\//)[0];
        hash<InternalLocationInfo> info = <InternalLocationInfo>{
            "scheme": scheme ?? "file",
        };
        FileLocationHandler::checkDynamicInit();
        *AbstractFileLocationHandler handler = cache{info.scheme};
        if (!handler) {
            # the error names the scheme only if it is a valid URL scheme, and gives no part of the location, which
            # can hold user information
            throw "LOCATION-ERROR", sprintf("unknown location scheme %y; known location schemes: %y",
                get_masked_url_scheme(info.scheme), keys cache);
        }
        info.handler = handler;

        # NOTE: the option string must be stripped from the location before the location is used in any error
        # message, so this cannot be folded into the checkOptions() call below; argument evaluation order would
        # capture the unstripped location
        info.opts = FileLocationHandler::getOptions(\location);
        # options given by the caller take precedence over options in the location string
        if (extra_opts) {
            info.opts += extra_opts;
        }
        info.scheme_given = exists scheme;
        # NOTE: handlers that report selfValidatesOptions() perform the unknown-option check themselves after
        # resolving the location; they cannot know the effective option set until then.  Default value and required
        # option processing is always performed
        info.opts = FileLocationHandler::checkOptions(location, handler, info.opts, read,
            !handler.selfValidatesOptions());

        # remove the scheme from the location
        if (exists scheme) {
            splice location, 0, info.scheme.length() + 3;
        }
        info.location = location;

        return info;
    }

    #! Returns a hash of options from the location string
    /** @throw PARSE-ERROR the options cannot be read or have a value that is not a literal; no part of the options is
        given
        @throw LOCATION-ERROR the options are neither key-value pairs nor a single word
        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT, SANDBOX-ERROR,
        STACK-LIMIT-EXCEEDED, PARSE-STACK-LIMIT-EXCEEDED, OUT-OF-MEMORY or MEMORY-ALLOCATION-ERROR the thread was
        stopped or reached a limit while it read the options; raised unchanged

        @note any other error keeps its code, and its description gives no part of the options
    */
    private static *hash<auto> getOptions(reference<string> location) {
        # a line feed can follow the options, as in a location that was read from a file
        *list<*string> match = (location =~ x/((?:{).*(?:}))(\n?)\z/);
        if (!match) {
            return;
        }
        string opt_str = match[0];
        # remove the options and any line feed after them from the location on exit
        on_exit {
            splice location, -(opt_str.length() + match[1].length());
        }
        # the option string is given in no error, as it can hold credentials; the location is given without it
        # (qore#8827)
        hash<auto> v;
        try {
            v = read_location_options(opt_str);
        } catch (hash<ExceptionInfo> ex) {
            if (LocationOptionStopErrors{ex.err}) {
                rethrow;
            }
            throw ex.err, sprintf("the option string of file location %y cannot be parsed%s",
                mask_diagnostic_url(location.substr(0, location.length() - opt_str.length() - match[1].length())),
                ex.desc);
        }
        # a single word is taken as the name of a flag, which is named in no error (qore#8827)
        return exists v.word ? {v.word: <FileLocationWordOption>{}} : v.opts;
    }

    #! Returns the text that names the functional domains of the module that the calling code is restricted from
    /** @return \c ": the calling code is restricted from the <names> functional domain(s)", or an empty string if
        the calling code is restricted from none of them; the text is built from the names of the domains only

        @note this module no longer calls it; it stays as the members of a public class are part of its signature
    */
    private static string getRestrictedDomainText() {
        list<string> denied = get_denied_domain_names(0, True);
        if (!denied) {
            return "";
        }
        return sprintf(": the calling code is restricted from the %s functional domain%s", denied.join(" and "),
            denied.size() > 1 ? "s" : "");
    }

    #! Loads the modules of the \c QORE_FILE_LOCATION_HANDLERS environment variable, if not yet done
    /** @throw PROGRAM-INTERRUPTED, THREAD-CANCELLED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT, STACK-LIMIT-EXCEEDED,
        PARSE-STACK-LIMIT-EXCEEDED the caller was stopped or reached a limit; the next caller goes on with the modules
        that are not loaded
    */
    private static checkDynamicInit() {
        if (dynamic_init) {
            return;
        }

        bool done = True;
        if (*string handlers = env_handlers) {
            foreach string mod in (handlers.split(PathSep)) {
                if (!FileLocationHandler::checkHandlerModule(mod)) {
                    done = False;
                }
            }
        }
        if (done) {
            dynamic_init = True;
        }
    }

    #! Loads one handler module if necessary, and reports its error once
    /** @return @ref False if the module is not loaded yet: it is being loaded by this thread, or by one that waits for
        this thread, as the initialization of a handler module can use this class, or it has an error that is still to
        be reported to a caller that may know it, or it is not library code and this caller cannot load it
    */
    private:internal static bool checkHandlerModule(string mod) {
        *string error;
        try {
            error = handler_modules.get(mod);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SHARED-INIT-ERROR" || ModuleLoadCycleErrors{ex.err}) {
                return False;
            }
            rethrow;
        }
        if (!exists error) {
            error = FileLocationHandler::loadOtherModule(mod);
            if (!exists error) {
                return False;
            }
        }
        if (error.val()) {
            if (FileLocationHandler::isRestrictedCaller()) {
                # the error can name paths of the host: it waits for a caller that may know them
                FileLocationHandler::reportNotLoaded(mod, "the module cannot be loaded; its error is reported to the "
                    "first caller that is not restricted");
                return False;
            }
            FileLocationHandler::reportLoadError(\reported_modules, mod, mod, error);
        }
        return True;
    }

    #! Reports once on \c stderr why a handler module is not loaded, if the calling code has terminal I/O
    /** @param reported the modules for which it has been done, @ref reported_modules or @ref reported_refusals
        @param mod the module
        @param name the module's name in the report
        @param error the text
    */
    private:internal static reportLoadError(reference<hash<string, bool>> reported, string mod, string name,
            string error) {
        # decided for the caller, whose restrictions the load does not see
        if (!SandboxManager::isTerminalIoAllowed()) {
            return;
        }
        {
            AutoLock al(handler_lock);
            if (reported{mod}) {
                return;
            }
            reported{mod} = True;
        }
        stderr.printf("error loading FileLocationHandler module %y: %s\n", name, error);
    }

    #! Reports once for restricted code that a handler module is not loaded, without a path of the host
    /** @param mod the module, of whose path only the last part is given
        @param reason the text, which must not name a path
    */
    private:internal static reportNotLoaded(string mod, string reason) {
        FileLocationHandler::reportLoadError(\reported_refusals, mod, basename(mod), reason);
    }

    #! Returns @ref True if a sandbox governs the calling code or it is restricted from any functional domain
    private:internal static bool isRestrictedCaller() {
        return SandboxManager::isCallerRestricted(-1) || !SandboxManager::isProcessWideRegistrationAllowed();
    }

    #! Loads a handler module that is not library code, such as one given by a path outside of the module path
    /** Code that a sandbox governs or that is restricted from any functional domain does not load it: the module would
        keep these restrictions, and the module loader does not let other code use a module that such code chose by its
        path

        @return an empty string if the module is loaded, the text of its error, or nothing if it cannot be loaded by
        this caller, or is being loaded by this thread, or by one that waits for this thread
    */
    private:internal static *string loadOtherModule(string mod) {
        string tid = gettid().toString();
        bool refused = FileLocationHandler::isRestrictedCaller();
        {
            AutoLock al(handler_lock);
            if (exists other_modules{mod}) {
                return other_modules{mod};
            }
            if (other_loads{mod}{tid}) {
                return;
            }
            if (!refused) {
                other_loads{mod}{tid} = True;
            }
        }
        if (refused) {
            FileLocationHandler::reportNotLoaded(mod, "the module cannot be loaded from the module path of the "
                "process; it is loaded for the first caller that is not restricted");
            return;
        }
        *string error;
        # also in a cancelled thread, which gets no lock
        on_exit defer_thread_cancel(sub () {
            AutoLock al(handler_lock);
            remove other_loads{mod}{tid};
            if (exists error && !exists other_modules{mod}) {
                other_modules{mod} = error;
            }
        });
        # a load of the same module in another thread is waited for here
        try {
            load_module(mod);
            error = "";
        } catch (hash<ExceptionInfo> ex) {
            # not loaded yet, as for a module of the module path (see checkHandlerModule())
            if (ModuleLoadCycleErrors{ex.err}) {
                return;
            }
            if (LocationOptionStopErrors{ex.err}) {
                rethrow;
            }
            error = get_exception_string(ex);
        }
        return error;
    }

    #! Loads a handler module; called only by @ref handler_modules
    /** @param mod a module of \c QORE_FILE_LOCATION_HANDLERS in the environment that the process started with

        @return an empty string, the text of the module's own error, which every load would give, or nothing if the
        module is not library code (see loadOtherModule())
    */
    private:internal static *string loadHandlerModule(string mod) {
        try {
            load_module(mod);
        } catch (hash<ExceptionInfo> ex) {
            if (LocationOptionStopErrors{ex.err} || ModuleLoadCycleErrors{ex.err}) {
                rethrow;
            }
            # a trusted build loads only library code
            if (ex.err == "MODULE-LOAD-ERROR") {
                return;
            }
            return get_exception_string(ex);
        }
        return "";
    }
}

#! An I/O poller that returns a retrieved resource with its metadata
/** Wraps the I/O poller that performs the retrieval and converts its output into a
    @ref FileLocationHandler::FileResourceResult "FileResourceResult" once the retrieval is complete.

    The conversion is performed in @ref continuePoll(), so an error found in the output, such as an HTTP error
    response, is raised there, exactly as the blocking retrieval raises it; @ref goalReached() returns @ref True
    only once the result is available.  No blocking I/O is performed: the wrapped poller drives all I/O.

    @see @ref filelocationhandler_resources

    @since FileLocationHandler 3.0
*/
public class FileResourcePollOperation inherits Qore::AbstractPollOperation<hash<FileResourceResult>> {
    private {
        #! The poller performing the retrieval
        Qore::AbstractPollOperation op;

        #! Converts the output of the wrapped poller into the result
        code<hash<FileResourceResult>(auto)> convert;

        #! The result, once available
        *hash<FileResourceResult> result;

        #! Serializes access from the caller and from an async I/O controller worker
        Mutex m();
    }

    #! Creates the poller
    /** @param op the poller performing the retrieval
        @param convert converts the output of \a op into the result once \a op has reached its goal; any exception
        it raises is raised by @ref continuePoll()
    */
    constructor(Qore::AbstractPollOperation op, code<hash<FileResourceResult>(auto)> convert) {
        self.op = op;
        self.convert = convert;
    }

    #! Returns the goal of the wrapped poller
    string getGoal() {
        return op.getGoal();
    }

    #! Returns the state of the wrapped poller
    string getState() {
        return op.getState();
    }

    #! Returns @ref True once the result is available
    bool goalReached() {
        AutoLock al(m);
        return exists result;
    }

    #! Continues the retrieval
    /** @return a poll hash while the retrieval needs more I/O, @ref nothing once the result is available

        @throw FILE-RESOURCE-ERROR the wrapped poller returned an unsupported value

        @note Any exception raised by the retrieval or by the conversion of its output is raised here
    */
    *hash<SocketPollInfo> continuePoll() {
        AutoLock al(m);
        if (exists result) {
            return;
        }
        *hash<SocketPollInfo> rv = op.continuePoll();
        if (rv || !op.goalReached()) {
            return rv;
        }
        result = convert(op.getOutput());
    }

    #! Returns the result, or @ref nothing if the retrieval is not complete
    *hash<FileResourceResult> getOutput() {
        AutoLock al(m);
        return result;
    }

    #! Aborts the retrieval
    abort() {
        op.abort();
    }

    #! Forwards completion to the wrapped poller
    onComplete(hash<SocketPollResultInfo> result) {
        op.onComplete(result);
    }

    #! Returns the binary data from the output of a poller that returns file data
    /** @param output the output of a poller returned by
        @ref FileLocationHandler::AbstractFileLocationHandler::getIoPollerForLocation() "getIoPollerForLocation()"

        @return the data as a binary value; @ref nothing is returned as an empty binary value

        @throw FILE-RESOURCE-ERROR \a output is not a binary value, a string, or @ref nothing
    */
    static binary getBinaryOutput(auto output) {
        switch (output.typeCode()) {
            case NT_NOTHING:
                return binary();
            case NT_BINARY:
                return output;
            case NT_STRING:
                return output.toBinary();
        }
        throw "FILE-RESOURCE-ERROR", sprintf("the I/O poller returned a value of type %y; expecting \"binary\", "
            "\"string\", or nothing", output.fullType());
    }
}

#! Returns the names of the functional domains in @p dom (or all @ref AbstractFileLocationHandler::DomainNames
#! when @p dom is 0) that the calling code (or lent borrower when @p lent is @ref True) is restricted from (qore#8827)
list<string> sub get_denied_domain_names(int dom, bool lent) {
    return map $1.key, AbstractFileLocationHandler::DomainNames.pairIterator(),
        (!dom || (dom & $1.value))
        && (lent ? SandboxManager::isLentToRestricted($1.value) : SandboxManager::isCallerRestricted($1.value));
}

#! The errors of parse_to_qore_literal_value() that are about the text; each of them is \c PARSE-ERROR for a location
const LocationOptionTextErrors = {
    "LITERAL-VALUE-ERROR": True,
    "PARSE-ERROR": True,
    "INVALID-DATE": True,
    "PARSE-HEX-ERROR": True,
    "BASE64-PARSE-ERROR": True,
};

#! The errors that stop the thread or report a limit; they are not about the options and are raised unchanged
const LocationOptionStopErrors = {
    "THREAD-CANCELLED": True,
    "PROGRAM-INTERRUPTED": True,
    "SANDBOX-TIMEOUT": True,
    "SANDBOX-MEMORY-LIMIT": True,
    "SANDBOX-ERROR": True,
    "STACK-LIMIT-EXCEEDED": True,
    "PARSE-STACK-LIMIT-EXCEEDED": True,
    "OUT-OF-MEMORY": True,
    "MEMORY-ALLOCATION-ERROR": True,
    "THREAD-CREATION-FAILURE": True,
};

#! The errors of a module load that would wait for a thread that waits for the loading thread
/** Another order of the threads avoids them, so they are not the module's own errors: a later call loads the module
*/
const ModuleLoadCycleErrors = {
    "CIRCULAR-MODULE-DEPENDENCY": True,
    "SHARED-INIT-CYCLE": True,
};

#! Reads the options of a location, without the location
/** The options are read as literal values only, in any depth, for every caller

    A caller that adds its own text to an error raises the errors in @ref LocationOptionStopErrors unchanged.

    @param text the options with their braces

    @return a hash with \c opts: the options, and \c word: the text, if the options are a single word, which is the name
    of an option that is on; \c opts has it with the value @ref True

    @throw PARSE-ERROR the text cannot be read or has a form that is not a literal value; the description is empty or
    has \c ": " and the reason, which gives no part of the text
    @throw LOCATION-ERROR the text is neither a hash nor a single word; the description is empty
    @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT, SANDBOX-ERROR,
    STACK-LIMIT-EXCEEDED, PARSE-STACK-LIMIT-EXCEEDED, OUT-OF-MEMORY or MEMORY-ALLOCATION-ERROR the thread was
    stopped or reached a limit while it read the text; raised unchanged

    @note any other error keeps its code and has an empty description, as its own could quote the text
*/
hash<auto> sub read_location_options(string text) {
    auto v;
    try {
        v = parse_to_qore_literal_value(text);
    } catch (hash<ExceptionInfo> ex) {
        if (LocationOptionStopErrors{ex.err}) {
            rethrow;
        }
        # the description of a LITERAL-VALUE-ERROR is fixed text; that of any other error can quote the options
        throw LocationOptionTextErrors{ex.err} ? "PARSE-ERROR" : ex.err,
            ex.err == "LITERAL-VALUE-ERROR" ? ": " + ex.desc : "";
    }
    if (v.typeCode() == NT_HASH) {
        # strip types before returning
        return {"opts": {} + v};
    }
    if (!v.strp()) {
        throw "LOCATION-ERROR", "";
    }
    return {"opts": {v: True}, "word": v};
}

#! Returns the options at the end of a location as the read and write methods of FileLocationHandler take them
/** Code that checks the options of a location before it uses the location reads them with this function, so that it
    checks the options that are used.

    @par Example:
    @code{.py}
*hash<auto> opts = get_location_options("https://example.com/data.csv{timeout=30000}");
    @endcode

    @param location the location with any options; it is not read and its scheme is not checked

    @return the options; if there is a single word between the braces, it is an option with the value @ref True;
    @ref nothing is returned if the location has no options

    @throw PARSE-ERROR the options cannot be read or have a value that is not a literal; no part of the options is given
    @throw LOCATION-ERROR the options are neither key-value pairs nor a single word
    @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT, SANDBOX-MEMORY-LIMIT, SANDBOX-ERROR,
    STACK-LIMIT-EXCEEDED, PARSE-STACK-LIMIT-EXCEEDED, OUT-OF-MEMORY or MEMORY-ALLOCATION-ERROR the thread was
    stopped or reached a limit while it read the options, which can be valid

    @note Code that checks a location must not use it after any error of this function: the check has not seen the
    options.  An error that is not listed here keeps its code, and its description gives no part of the options.

    @see @ref filelocationhandler_options

    @since %FileLocationHandler 3.12
*/
public *hash<auto> sub get_location_options(string location) {
    *string text = (location =~ x/((?:{).*(?:}))$/)[0];
    if (!text) {
        return;
    }
    try {
        return read_location_options(text).opts;
    } catch (hash<ExceptionInfo> ex) {
        if (LocationOptionStopErrors{ex.err}) {
            rethrow;
        }
        throw ex.err, "the options of the location cannot be parsed" + ex.desc;
    }
}
}

namespace Priv {
hashdecl InternalLocationInfo {
    string scheme;
    string location;
    *hash<auto> opts;
    AbstractFileLocationHandler handler;
    #! True if the location was given with a scheme
    bool scheme_given;
}
}