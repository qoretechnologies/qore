# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OneDriveDataProvider module definition

/* OneDriveDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OneDriveDataProvider module
public namespace OneDriveDataProvider {
#! The OneDrive data provider common base class
/** Uses RestClientIo for async-capable multiplexed HTTP connections.
*/
public class OneDriveDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "oauth2_client_id": <DataProviderOptionInfo>{
                "display_name": "OAuth2 client ID",
                "short_desc": "The OAuth2 client ID for Microsoft Graph API",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The OAuth2 client ID from your Azure app registration",
            },
            "oauth2_client_secret": <DataProviderOptionInfo>{
                "display_name": "OAuth2 client secret",
                "short_desc": "The OAuth2 client secret for Microsoft Graph API",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The OAuth2 client secret from your Azure app registration",
                "sensitive": True,
            },
            "tenant": <DataProviderOptionInfo>{
                "display_name": "Tenant ID",
                "short_desc": "Azure AD tenant ID",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "Azure AD tenant ID; use `common` for multi-tenant apps (default), or a specific "
                    "tenant ID",
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(
                    new Type("RestClientIo::RestClientIo"), NOTHING, {
                        DTT_ClientOnly: True,
                    }),
                "desc": "The REST client object to use",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "The options to use when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the RestClientIo constructor; only used if a RestClientIo object is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };

        #! IO errors for REST retries
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Max retries
        const MaxIoRetries = 5;
    }

    private {
        #! The REST client object for API calls (async-capable)
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.restclient) {
            rest = copts.restclient;
        }

        if (!rest) {
            if (!copts.oauth2_client_id || !copts.oauth2_client_secret) {
                throw "CONSTRUCTOR-ERROR", "missing 'oauth2_client_id' and 'oauth2_client_secret' arguments "
                    "for OneDrive API communication";
            }
            hash<auto> opts;
            opts += copts.restclient_options + {
                "oauth2_client_id": copts.oauth2_client_id,
                "oauth2_client_secret": copts.oauth2_client_secret,
            };
            if (copts.tenant) {
                opts.tenant = copts.tenant;
            }
            rest = new OneDriveRestClient::OneDriveRestClientIo(opts);
        }
    }

    #! Returns the REST client object
    *RestClientIo::RestClientIo getRestClient() {
        return rest;
    }

    #! Sets the logger of the data provider and of its REST client
    /** The REST client gets the logger only if the calling code may give it to it (see
        @ref Logger::LoggerWrapper::mayGiveLoggerTo() "LoggerWrapper::mayGiveLoggerTo()"), and keeps its logger
        otherwise; a client that was given to the data provider gets the logger too, for all of its users

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a data provider that its sandbox did not create (see
        @ref Logger::LoggerWrapper::setLogger() "LoggerWrapper::setLogger()")
    */
    setLogger(*LoggerInterface logger) {
        # the owner check, then the REST client (read once here), which gets the logger only if the caller may give it
        # to it, and the logger of the provider, which its child providers get: all or nothing
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Returns the Microsoft Graph path prefix identifying the drive this provider addresses
    /** Every drive-item request in this module is rooted here: \c "<base>/items/{id}",
        \c "<base>/root/children", \c "<base>/root:/{path}:/content" and so on.  OneDrive
        addresses the signed-in user's own drive, which Graph spells \c "me/drive".

        The prefix is a method rather than a literal because the drive-item API is not
        OneDrive-specific: a SharePoint document library is the same API rooted at
        \c "sites/{site-id}/drives/{drive-id}" or \c "drives/{drive-id}".  A subclass that
        overrides this reuses every leaf provider in this module unchanged.

        @param req the request (or search / reference-data option) hash for the call being built,
        if any; OneDrive always addresses the signed-in user's own drive and therefore ignores it,
        but a subclass whose drive is selected per request — as a SharePoint document library is,
        by its \c drive_id option — resolves the drive from here.  It is @ref nothing for calls
        that carry no options, such as the change feed.

        @return the Graph path prefix for this provider's drive, with no trailing slash

        @note public rather than private because it is overridden from a *sibling* branch of the
        class hierarchy: SharePointDataProvider combines its own policy base with these leaf
        providers, and a private method declared in one branch is not reachable from the execution
        context of the other.

        @since %OneDriveDataProvider 1.0
    */
    string getDriveBasePath(*hash<auto> req) {
        return "me/drive";
    }

    #! Returns a drive item ID as it is written in a request path
    /** A drive item is addressed by ID as <tt>/drives/{drive-id}/items/{item-id}</tt> (see
        <a href="https://learn.microsoft.com/en-us/graph/api/driveitem-get?view=graph-rest-1.0">Get driveItem</a>);
        an item ID is one segment of the path made of letters, digits, \c "!", \c "-", \c "_" and \c "." (a OneDrive
        ID such as \c "0123456789AB!123", or a SharePoint and OneDrive for Business ID such as
        \c "01BYE5RZ6QN3ZWBTUFOFD3GSPGOHDJD36K"); any other value is refused rather than written into the path,
        where it could address another resource

        @param id the item ID
        @param what what the ID is, for the exception message

        @return the item ID

        @throw ONEDRIVE-ITEM-ERROR the value is not an item ID
        @throw VALUE-ERROR the value's encoding is invalid, or it has a NUL character

        @since %OneDriveDataProvider 1.0
    */
    static string getItemIdPathSegment(string id, string what = "item ID") {
        OneDriveDataProviderBase::checkPathValue(id, what);
        if (id !~ /^[A-Za-z0-9!_.-]+\z/ || id == "." || id == "..") {
            throw "ONEDRIVE-ITEM-ERROR", sprintf("%y is not a drive item ID (%s): an item ID is made of letters, "
                "digits, '!', '-', '_' and '.'", id, what);
        }
        return id;
    }

    #! Returns a drive item path as it is written after \c "root:" in a request path
    /** A drive item is addressed by path as <tt>/drives/{drive-id}/root:/{item-path}</tt>, closed with \c ":"
        when another segment follows (see
        <a href="https://learn.microsoft.com/en-us/graph/onedrive-addressing-driveitems">Addressing a driveItem
        </a>); the path is given decoded, with or without a leading \c "/", and each of its segments is
        percent-encoded; an empty segment, \c "." and \c ".." are refused

        @param path the item path, relative to the root of the drive
        @param followed @ref True if another segment follows the path, so that it is closed with \c ":"

        @return the path with a leading \c "/", each of its segments percent-encoded

        @throw ONEDRIVE-ITEM-ERROR the value is not an item path
        @throw VALUE-ERROR the value's encoding is invalid, or it has a NUL character

        @par Example:
        @code{.py}
# "/Documents/My%20File.xlsx"
string path = OneDriveDataProviderBase::getItemPathSegments("/Documents/My File.xlsx");
        @endcode

        @since %OneDriveDataProvider 1.0
    */
    static string getItemPathSegments(string path, bool followed = False) {
        OneDriveDataProviderBase::checkPathValue(path, "item path");
        string p = path;
        if (p.val() && p[0] == "/") {
            splice p, 0, 1;
        }
        list<string> segs = p.val() ? p.split("/") : ();
        # split() drops a trailing empty segment, which is refused as an empty one in the path is
        bool ok = segs.size() > 0 && p[p.length() - 1] != "/";
        foreach string seg in (segs) {
            if (seg == "" || seg == "." || seg == "..") {
                ok = False;
                break;
            }
        }
        if (!ok) {
            throw "ONEDRIVE-ITEM-ERROR", sprintf("%y is not a drive item path: a path is a list of names separated "
                "by '/', none of them empty, '.' or '..'", path);
        }
        return "/" + (map encode_url($1, True), segs).join("/") + (followed ? ":" : "");
    }

    #! Returns a drive item name as it is written as one segment of a request path
    /** @param name the item name; it has no \c "/" or <tt>\\</tt>, and is not empty, \c "." or \c ".."

        @return the name, percent-encoded

        @throw ONEDRIVE-ITEM-ERROR the value is not an item name
        @throw VALUE-ERROR the value's encoding is invalid, or it has a NUL character

        @since %OneDriveDataProvider 1.0
    */
    static string getItemNameSegment(string name) {
        OneDriveDataProviderBase::checkPathValue(name, "item name");
        if (!name.val() || name == "." || name == ".." || name.find("/") >= 0 || name.find("\\") >= 0) {
            throw "ONEDRIVE-ITEM-ERROR", sprintf("%y is not a drive item name: a name is not empty, '.' or '..', "
                "and has no '/' or '\\'", name);
        }
        return encode_url(name, True);
    }

    #! Returns the OData string literal of a string: in single quotes, with each single quote doubled
    /** @param str the string

        @return the OData string literal, in UTF-8

        @throw VALUE-ERROR the string's encoding is invalid, or it has a NUL character

        @since %OneDriveDataProvider 1.0
    */
    static string getODataStringLiteral(string str) {
        OneDriveDataProviderBase::checkPathValue(str, "string");
        if (str.encoding() != "UTF-8") {
            str = convert_encoding(str, "UTF-8");
        }
        # the string is valid in its encoding, so replace() processes all of it
        return "'" + replace(str, "'", "''") + "'";
    }

    #! Checks that a value can be written in a request path
    /** @param v the value
        @param what what the value is, for the exception message

        @throw VALUE-ERROR the value's encoding is invalid, or it has a NUL character
    */
    static private checkPathValue(string v, string what) {
        try {
            # a conversion to the same encoding would not check it
            string check = convert_encoding(v, v.encoding() == "UTF-8" ? "UTF-16BE" : "UTF-8");
            remove check;
        } catch (hash<ExceptionInfo> ex) {
            throw "VALUE-ERROR", sprintf("the %s given is not valid in its encoding (%s): %s: %s", what,
                v.encoding(), ex.err, ex.desc);
        }
        # checked after the encoding, as a search in a string with an invalid encoding raises another error
        if (v.find(chr(0)) >= 0) {
            throw "VALUE-ERROR", sprintf("the %s given has a NUL character", what);
        }
    }

    #! Returns the reference data types supported by this provider
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "folders": True,
            "drives": True,
            "items": True,
        };
    }

    #! Returns reference data for the given type
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "folders": return getReferenceFolders(action_opts);
            case "drives": return getReferenceDrives(action_opts);
            case "items": return getReferenceItems(action_opts);
        }
    }

    #! Returns reference data for folders (lists folders from root)
    private *list<hash<AllowedValueInfo>> getReferenceFolders(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            string path = getDriveBasePath(action_opts) + "/root/children?$top=200&$filter=folder%20ne%20null"
                "&$select=id,name,parentReference";
            hash<auto> response = doRestCommand("GET", path);
            foreach hash<auto> item in (response.body.value) {
                rv += <AllowedValueInfo>{
                    "display_name": item.name,
                    "short_desc": item.name,
                    "desc": item.name,
                    "value": string(item.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceFolders: error: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns reference data for items (files and folders from root)
    private *list<hash<AllowedValueInfo>> getReferenceItems(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            string path = getDriveBasePath(action_opts) + "/root/children?$top=200&$select=id,name,folder";
            hash<auto> response = doRestCommand("GET", path);
            foreach hash<auto> item in (response.body.value) {
                string type_label = item.folder ? "folder" : "file";
                rv += <AllowedValueInfo>{
                    "display_name": item.name,
                    "short_desc": sprintf("%s (%s)", item.name, type_label),
                    "desc": sprintf("%s (%s)", item.name, type_label),
                    "value": string(item.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceItems: error: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns reference data for drives
    private *list<hash<AllowedValueInfo>> getReferenceDrives(*hash<auto> action_opts) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> response = doRestCommand("GET", "me/drives?$select=id,name,driveType");
            foreach hash<auto> drive in (response.body.value) {
                string display = drive.name ?? drive.driveType ?? drive.id;
                rv += <AllowedValueInfo>{
                    "display_name": display,
                    "short_desc": sprintf("%s (%s)", display, drive.driveType ?? "unknown"),
                    "desc": sprintf("%s (%s)", display, drive.driveType ?? "unknown"),
                    "value": string(drive.id),
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceDrives: error: %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Makes a REST call and returns the response; handles rate limit and I/O errors
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST %y %y body: %s", method, http_mask_url(path), http_get_value_summary(body));
                }
                switch (method.upr()) {
                    case "GET":
                        return rest.restGet(path, hdr);
                    case "POST":
                        return rest.restPost(path, body, hdr);
                    case "PUT":
                        return rest.restPut(path, body, hdr);
                    case "PATCH":
                        return rest.restPatch(path, body, hdr);
                    case "DELETE":
                        return rest.restDel(path, body, hdr);
                    default:
                        return rest.restDoRequest(method, path, body, hdr);
                }
            } catch (hash<ExceptionInfo> ex) {
                if (retry(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex, path), ex.arg;
            }
        }
    }

    #! Makes a REST call with a body that must reach the server byte for byte
    /** Graph's content endpoints (\c ".../content", \c ".../createUploadSession" chunks) take the file
        bytes as the request body, but the connection's data serialization is \c "json", and
        @ref doRestCommand() hands the body to that codec: a @ref binary body is then base64-encoded
        into a JSON string, so 256 bytes of file content are stored as 346 bytes of quoted base64.
        Graph accepts it and returns success, so the corruption is only visible in a byte comparison
        of the downloaded file.

        This method uses the client's raw request path instead, where the caller owns both the body
        and the \c Content-Type and no codec runs.  Note that it does <b>not</b> work to call
        \c setSerialization("bin") around the request: that mutates client-wide state, and the client
        is shared between provider objects and threads, so a concurrent JSON call would be silently
        serialized as binary.

        @param method the HTTP method
        @param path the URI path
        @param body the request body, sent verbatim
        @param content_type the content type of \a body
        @param hdr any additional headers

        @return the REST response

        @since %OneDriveDataProvider 1.0
    */
    private hash<auto> doRestRawCommand(string method, string path, data body, string content_type,
            *hash<auto> hdr) {
        hdr = (hdr ?? {}) + {"Content-Type": content_type};
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("REST (raw) %y %y %d byte(s) %y", method, http_mask_url(path), body.size(), content_type);
                }
                return rest.restDoRawRequest(method, path, body, hdr);
            } catch (hash<ExceptionInfo> ex) {
                if (retry(method, ex, \retries)) {
                    continue;
                }
                rethrow ex.err, getApiErrorDesc(ex, path), ex.arg;
            }
        }
    }

    #! Returns an enriched error description that includes the Microsoft Graph API error message if available
    /** OneDrive is served via Microsoft Graph, which uses the OData-style error envelope:
        \c {"error": {"code": "...", "message": "...", "innerError": {"code": "...", ...},
        "details": [{...}, ...]}}. The \c message is the developer-facing prose and \c code is a
        machine-readable identifier (e.g. \c itemNotFound, \c InvalidAuthenticationToken).
        \c innerError is optional and may carry a more specific nested code plus request metadata
        (documented as lowercase \c innererror in the resource spec but emitted as \c innerError in
        practice — both casings are probed). \c details[] is populated for batch/multi-operation
        failures and contains error objects with the same shape.
    */
    private string getApiErrorDesc(hash<ExceptionInfo> ex, string path) {
        string desc = ex.desc;
        # ex.arg is of any type: only a hash is read (qore#9047)
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        auto body = arg.body;
        if (body.typeCode() == NT_HASH && body.error.typeCode() == NT_HASH) {
            auto err = body.error;
            *string message = DataProvider::DataProviderErrorUtil::firstStringAt(err, ("message",));
            *string code = DataProvider::DataProviderErrorUtil::firstStringAt(err, ("code",));
            *string inner_code = DataProvider::DataProviderErrorUtil::firstStringAt(
                err, ("innerError.code", "innererror.code"));

            string primary;
            if (message.val() && code.val()) {
                primary = sprintf("%s (code: %s)", message, code);
            } else if (message.val()) {
                primary = message;
            } else if (code.val()) {
                primary = code;
            }
            if (inner_code.val() && inner_code != code) {
                primary = primary.val()
                    ? primary + sprintf(" [inner: %s]", inner_code)
                    : sprintf("[inner: %s]", inner_code);
            }
            if (primary.val()) {
                desc += ": " + primary;
            }

            # details[] is populated for batch operations (each entry same shape as top-level error)
            if (err.details.typeCode() == NT_LIST && err.details) {
                list<string> parts = ();
                foreach auto d in (err.details) {
                    if (d.typeCode() != NT_HASH) {
                        continue;
                    }
                    *string dm = DataProvider::DataProviderErrorUtil::firstStringAt(d, ("message",));
                    *string dc = DataProvider::DataProviderErrorUtil::firstStringAt(d, ("code",));
                    string p;
                    if (dm.val() && dc.val()) {
                        p = sprintf("%s (code: %s)", dm, dc);
                    } else if (dm.val()) {
                        p = dm;
                    } else if (dc.val()) {
                        p = dc;
                    }
                    if (p.val()) {
                        push parts, p;
                    }
                }
                if (parts) {
                    desc += " [" + join("; ", parts) + "]";
                }
            }
        }
        return sprintf("%s (request path: %y)", desc, arg.request_path ?? path);
    }

    #! Returns True if the error indicates that the operation should be retried
    private bool retry(string method, hash<ExceptionInfo> ex, reference<int> retries) {
        # nothing is retried while retries are suppressed (see DataProviderRetryUtil::runWithoutRetries())
        if (DataProviderRetryUtil::retriesSuppressed()
                || !RestClientIo::RestClientIo::canRepeatRequest(method, ex)) {
            return False;
        }
        # retry on I/O errors
        if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            warn("Technical error making REST call: %s; retrying", log_get_masked_exception_summary(ex));
            return True;
        }
        # retry on rate limit (429)
        hash<auto> arg = get_exception_arg_hash(ex.arg);
        if (ex.err == "REST-RESPONSE-ERROR" && arg.status_code == 429) {
            if (++retries == MaxIoRetries) {
                LoggerWrapper::error("Maximum retries exceeded (%d)", retries);
                return False;
            }
            # use retry-after header if available
            *string retry_after = arg.headers."retry-after";
            int wait_secs = retry_after.val() ? retry_after.toInt() : (1 << retries);
            warn("Rate limited (429); waiting %d second(s) before retry %d", wait_secs, retries);
            sleep(wait_secs);
            return True;
        }
        return False;
    }

    private *string getUpdateConnectionUnsupportedReasonImpl() {
        return UCUR_CLIENT;
    }

    private bool updateConnectionTokenImpl(hash<DataProvider::ConnectionTokenInfo> info) {
        return rest
            ? rest.updateToken(info.token_type, info.token, info.refresh_token, info.token_expiry, True) : False;
    }
}
}
