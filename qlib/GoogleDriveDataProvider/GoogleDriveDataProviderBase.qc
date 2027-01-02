# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GoogleDriveDataProviderBase.qc common base class for the GoogleDriveDataProvider module

/*  GoogleDriveDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Sets the masked chain of the exception being handled, or drops it if it cannot be set (qoretechnologies/qore#8755)
sub set_masked_chain(*hash<auto> next) {
    bool chained;
    try {
        if (next) {
            set_exception_chain(next);
        } else {
            set_exception_chain();
        }
        chained = True;
    } catch () {
        # the chain is unchanged: it is dropped below, as it may not be masked
    }
    if (!chained) {
        set_exception_chain();
    }
}

#! Returns the masked form of an error of a request to the session of a resumable upload
/** The server can give the ID of the upload in its answer, which the error has in its description and argument

    @param ex the error
    @param session_path the path of the session with its query arguments

    @return the error with the upload IDs masked in its description, argument and chained exceptions; if the path has no
    upload ID, the whole path is masked
*/
hash<ExceptionInfo> sub mask_upload_session_error(hash<ExceptionInfo> ex, string session_path) {
    list<string> secrets;
    *string id = (session_path =~ x/[?&]upload_id=([^&#]+)/i)[0];
    if (id.val()) {
        # as it is in the path, and decoded
        secrets = (id, decode_url(id));
    } else {
        secrets = (session_path,);
    }
    # the answer can give another ID in this header; the REST client masks the ID in a Location header
    if (ex.arg.typeCode() == NT_HASH && ex.arg.headers.typeCode() == NT_HASH) {
        map secrets += $1.toString(), cast<*softlist<auto>>(ex.arg.headers."x-guploader-uploadid"), $1.val();
    }
    return Logger::MaskingLoggerWrapper::maskException(ex, (string sub (string text) {
        text = Logger::log_mask_values(text, secrets);
        # the ID in another address; also in a JSON string
        text =~ s/(upload_id(?:=|%3D|\\u003d))[^&#\x22\x27\\\s<>]+/$1<masked>/gi;
        return text;
    },));
}

#! contains all public definitions in the GoogleDriveDataProvider module
public namespace GoogleDriveDataProvider {
#! The Google Drive data provider common base class
/** Holds the REST client and the request plumbing shared by every action provider in this module.

    Uses \c RestClientIo for async-capable multiplexed connections.
*/
public class GoogleDriveDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "oauth2_client_id": <DataProviderOptionInfo>{
                "display_name": "OAuth2 client ID",
                "short_desc": "The OAuth2 client ID for the Google Drive API",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The OAuth2 client ID from the Google Cloud project used to reach Drive",
            },
            "oauth2_client_secret": <DataProviderOptionInfo>{
                "display_name": "OAuth2 client secret",
                "short_desc": "The OAuth2 client secret for the Google Drive API",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The OAuth2 client secret from the Google Cloud project used to reach Drive",
                "sensitive": True,
            },
            "restclient": <DataProviderOptionInfo>{
                "display_name": "REST client",
                "short_desc": "The REST client object to use",
                "type": AbstractDataProviderType::get(new Type("RestClientIo::RestClientIo"), NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "The REST client object to use",
            },
            "restclient_options": <DataProviderOptionInfo>{
                "display_name": "REST client options",
                "short_desc": "Options used when creating a REST client",
                "type": AbstractDataProviderType::get(AutoHashType, NOTHING, {
                    DTT_ClientOnly: True,
                }),
                "desc": "Options to the `GoogleRestClientIo` constructor; only used if a REST client object is "
                    "created for a call",
                "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
            },
        };

        #! I/O errors worth retrying
        const RetrySet = {
            "SOCKET-SSL-ERROR": True,
            "SOCKET-CLOSED": True,
        };

        #! Maximum I/O retries
        const MaxIoRetries = 3;
    }

    private {
        #! The REST client object for API calls
        *RestClientIo::RestClientIo rest;
    }

    #! Creates the object from a RestClientIo client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Creates the object from constructor options
    /** @param options the constructor options
        @param con_opts the option set to validate \a options against; a watch provider passes its own larger
        set, since @ref checkOptions() rejects any option the given set does not declare and a watch provider
        takes options (the poll interval, the folder to watch) that an action provider does not
    */
    constructor(*hash<auto> options,
            hash<string, hash<DataProviderOptionInfo>> con_opts = ConstructorOptions) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", con_opts, options);
        if (copts.restclient) {
            rest = copts.restclient;
        } else {
            if (!copts.oauth2_client_id || !copts.oauth2_client_secret) {
                throw "CONSTRUCTOR-ERROR", "missing 'oauth2_client_id' and 'oauth2_client_secret' options "
                    "required for Google Drive API communication";
            }
            rest = new GoogleRestClient::GoogleRestClientIo((copts.restclient_options ?? {}) + {
                "oauth2_client_id": copts.oauth2_client_id,
                "oauth2_client_secret": copts.oauth2_client_secret,
                "api_profile": "drive",
            });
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

    #! Returns the reference data types supported by this provider
    *hash<string, bool> getSupportedReferenceData() {
        return {
            "folders": True,
            "files": True,
            "shared_drives": True,
        };
    }

    #! Returns reference data for the given type
    private *list<hash<AllowedValueInfo>> getReferenceDataImpl(string type, *hash<auto> action_opts) {
        switch (type) {
            case "folders": return getReferenceItems(True);
            case "files": return getReferenceItems(False);
            case "shared_drives": return getSharedDriveReferenceData();
        }
    }

    #! Returns the shared drives the user can reach as reference values
    /** @return the reference values, or an empty list if they cannot be retrieved

        @note Errors are logged and swallowed: reference data populates a UI picker, and a personal account -
        which has no shared drives at all - must degrade to an empty list rather than break the form
    */
    private *list<hash<AllowedValueInfo>> getSharedDriveReferenceData() {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            hash<auto> resp = doRestCommand("GET", sprintf("/drive/v3/drives?pageSize=%d&fields=%s", MaxDrivePageSize,
                encode_url("drives(id,name)", True)));
            foreach hash<auto> d in (resp.body.drives) {
                if (!d.id.val()) {
                    continue;
                }
                rv += <AllowedValueInfo>{
                    "display_name": d.name ?? d.id,
                    "short_desc": d.name ?? d.id,
                    "desc": d.name ?? d.id,
                    "value": d.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getSharedDriveReferenceData(): %s", log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Returns reference data for files or folders
    /** @param folders if folders rather than files should be listed

        @return the reference values, or an empty list if they cannot be retrieved

        @note Errors are logged and swallowed: reference data populates a UI picker, and an expired token or a
        narrow scope must degrade to an empty list rather than break the form
    */
    private *list<hash<AllowedValueInfo>> getReferenceItems(bool folders) {
        list<hash<AllowedValueInfo>> rv = ();
        try {
            string q = folders
                ? "mimeType = '" + FolderMimeType + "' and trashed = false"
                : "mimeType != '" + FolderMimeType + "' and trashed = false";
            hash<auto> resp = doRestCommand("GET", "/drive/v3/files?pageSize=200&fields="
                + encode_url("files(id,name,mimeType)", True) + "&q=" + encode_url(q, True));
            foreach hash<auto> f in (resp.body.files) {
                rv += <AllowedValueInfo>{
                    "display_name": f.name,
                    "short_desc": f.name,
                    "desc": f.name,
                    "value": f.id,
                };
            }
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "getReferenceItems(folders: %y): %s", folders,
                log_get_masked_exception_summary(ex));
        }
        return rv;
    }

    #! Makes a REST call and returns the response; retries transient I/O errors
    /** @param method the HTTP method
        @param path the URI path
        @param body the request body, if any
        @param hdr any additional request headers

        @return the response

        @throw GOOGLE-DRIVE-ERROR the request failed; the Drive error reason and message are included when the
        response carried them
    */
    private hash<auto> doRestCommand(string method, string path, auto body, *hash<auto> hdr) {
        return doRestCommandIntern(method, path, body, hdr, False);
    }

    #! Makes a REST call with a body that must reach the server exactly as given; retries transient I/O errors
    /** The REST client serializes a request body into its configured data format, so a \c binary body is
        base64-encoded into a JSON or YAML document and a \c Content-Type set by the caller has \c ";charset="
        appended to it.  For a Drive upload that is fatal twice over: the server receives a quoted base64 string
        rather than the bytes, and the \c multipart/related boundary parameter is corrupted -- which is exactly
        what Drive reports as <tt>Invalid multipart request with 0 mime parts</tt>.

        This sends the body through unchanged and leaves \c Content-Type to the caller.

        @param method the HTTP method
        @param path the URI path
        @param body the already-serialized request body
        @param hdr the request headers; the caller sets \c Content-Type
        @param call_opts options of the REST client for this request only

        @return the response

        @throw GOOGLE-DRIVE-ERROR the request failed; the Drive error reason and message are included when the
        response carried them
    */
    private hash<auto> doRawRestCommand(string method, string path, *data body, *hash<auto> hdr,
            *hash<auto> call_opts) {
        return doRestCommandIntern(method, path, body, hdr, True, NOTHING, call_opts);
    }

    #! Common request path for @ref doRestCommand() and @ref doRawRestCommand()
    /** @param method the HTTP method
        @param path the URI path
        @param body the request body, if any
        @param hdr any additional request headers
        @param raw if the body is already serialized and must be sent unchanged
        @param raw_response if the body of the response is the content of a file and must be returned unchanged
        @param call_opts options of the REST client for this request only, if \a raw is @ref True "True"

        @return the response

        @throw GOOGLE-DRIVE-ERROR the request failed
    */
    private hash<auto> doRestCommandIntern(string method, string path, auto body, *hash<auto> hdr, bool raw,
            *bool raw_response, *hash<auto> call_opts) {
        path = GoogleDriveDataProviderBase::addSharedDriveSupport(path);
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("Google Drive %s %y", method, http_mask_url(path));
                }
                if (raw) {
                    return rest.restDoRawRequestWithOptions(method.upr(), path, body, hdr, call_opts);
                }
                if (raw_response) {
                    return rest.restDoRequestWithOptions(method.upr(), path, body, hdr, {"raw_response": True});
                }
                switch (method.upr()) {
                    case "GET":    return rest.restGet(path, hdr);
                    case "POST":   return rest.restPost(path, body, hdr);
                    case "PUT":    return rest.restPut(path, body, hdr);
                    case "PATCH":  return rest.restPatch(path, body, hdr);
                    case "DELETE": return rest.restDel(path, body, hdr);
                }
                throw "GOOGLE-DRIVE-ERROR", sprintf("unsupported HTTP method %y", method);
            } catch (hash<ExceptionInfo> ex) {
                if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                        && RestClientIo::RestClientIo::canRepeatRequest(method, ex) && retries < MaxIoRetries) {
                    ++retries;
                    debug("Google Drive I/O error %s; retrying (%d/%d)", log_get_masked_exception_code(ex), retries,
                        MaxIoRetries);
                    continue;
                }
                throwDriveError(ex, method, path);
            }
        }
    }

    #! Throws an exception carrying the Drive error reason and message when the response provided them
    /** The Drive API reports failures as a JSON document naming a reason such as \c notFound,
        \c insufficientFilePermissions, or \c storageQuotaExceeded.  Without unpacking it the caller sees only an
        HTTP status, which does not distinguish a missing file from one the token's scope cannot reach - the
        single most common misconfiguration with the narrower \c drive.file scope.

        @param ex the original exception
        @param method the HTTP method used
        @param path the URI path
    */
    static nothing throwDriveError(hash<ExceptionInfo> ex, string method, string path) {
        *hash<auto> arg = GoogleDriveDataProviderBase::getErrorArg(ex.arg);
        *hash<auto> err = arg."response-body".error ?? arg.body.error;
        if (err.message.val()) {
            *string reason = err.errors[0].reason ?? err.status;
            throw "GOOGLE-DRIVE-ERROR", sprintf("%s %s failed: %s%s", method, path,
                reason.val() ? reason + ": " : "", err.message), ex.arg;
        }
        throw "GOOGLE-DRIVE-ERROR", sprintf("%s %s failed: %s: %s", method, path, ex.err, ex.desc), ex.arg;
    }

    #! Returns an exception argument as a plain hash, so that keys it may not carry can be probed
    /** The REST client raises its errors with a \c hash<RestResponseInfo> argument, and reading a member a
        hashdecl does not declare throws \c INVALID-MEMBER rather than returning @ref nothing.  Probing for the
        response body therefore replaced every failed request's real error -- the Drive reason and message this
        method exists to surface -- with an unrelated \c INVALID-MEMBER from the error path itself.

        Adding an empty hash widens the value to a plain hash, after which an undeclared key simply reads as
        @ref nothing.

        @param arg the exception argument

        @return the argument as a plain hash, or @ref nothing if it is not a hash
    */
    static *hash<auto> getErrorArg(auto arg) {
        if (arg.typeCode() != NT_HASH) {
            return;
        }
        return arg + {};
    }

    #! Adds shared drive support to a Drive API request path
    /** Every Drive endpoint addressing a file, a permission, a revision, or a change accepts
        \c supportsAllDrives.  Without it a business account cannot reach any content held on a shared drive
        (formerly a "Team Drive") at all: the API answers as though the item did not exist, so the failure looks
        like a missing file rather than a missing capability.

        Google's guidance is that an application supporting shared drives sends the parameter on every such
        request, so it is added centrally here rather than at each call site, where a newly added action would
        silently omit it and reintroduce the gap.

        The parameter is added only to this module's own API paths, and never when the caller has already set it
        (which is how @ref GoogleDriveListFilesDataProvider passes the rest of the shared-drive parameters).

        @param path the URI path

        @return the path with the parameter added, or unchanged when it does not apply
    */
    static string addSharedDriveSupport(string path) {
        # NOTE: "/drive/v3/drives" is deliberately not matched; the shared-drive collection endpoint itself takes
        # no such parameter, and it is the one endpoint that is always about shared drives
        if (!(path =~ /^\/(upload\/)?drive\/v3\/(files|permissions|changes)/)) {
            return path;
        }
        # a resumable upload session URI is generated by the server and must be used exactly as given; the
        # shared drive it belongs to was settled when the session was opened, and adding anything to the URI
        # here would alter a target the server chose
        if (path.find("upload_id=") != -1) {
            return path;
        }
        if (path.find("supportsAllDrives=") != -1) {
            return path;
        }
        return path + (path.find("?") == -1 ? "?" : "&") + "supportsAllDrives=true";
    }

    #! Retrieves a file's metadata resource
    /** @param file_id the Drive file ID

        @return the Drive file resource
    */
    private hash<auto> getFileMetadata(string file_id) {
        return doRestCommand("GET", sprintf("/drive/v3/files/%s?fields=%s", encode_url(file_id, True),
            encode_url(GoogleDriveDataProviderBase::getFileFields(), True))).body;
    }

    #! Retrieves raw content from the given path
    /** The content type of the response is that of the file, so the body is not deserialized

        @param path the URI path

        @return the content as binary
    */
    private binary getRawContent(string path) {
        hash<auto> resp = doRestCommandIntern("GET", path, NOTHING, {"Accept": "*/*"}, False, True);
        if (resp.body.typeCode() == NT_BINARY) {
            return resp.body;
        }
        return binary(resp.body ?? "");
    }

    #! Retrieves raw content from the given path as an input stream
    /** The response headers and status are checked before returning (so error responses still raise
        \c GOOGLE-DRIVE-ERROR with the unpacked Drive error reason and message); the body is read incrementally
        from the network as the stream is read.

        @param path the URI path

        @return an input stream of the response content

        @throw GOOGLE-DRIVE-ERROR the request failed
    */
    private Qore::InputStream getRawContentStream(string path) {
        path = GoogleDriveDataProviderBase::addSharedDriveSupport(path);
        int retries = 0;
        while (True) {
            try {
                if (isDebugEnabled()) {
                    debug("Google Drive stream GET %y", http_mask_url(path));
                }
                return rest.restDoRawRequestInputStream("GET", path, NOTHING, {"Accept": "*/*"}).stream;
            } catch (hash<ExceptionInfo> ex) {
                if (DataProviderRetryUtil::isRetriableTransportError(ex, RetrySet)
                        && RestClientIo::RestClientIo::canRepeatRequest("GET", ex) && retries < MaxIoRetries) {
                    ++retries;
                    debug("Google Drive stream I/O error %s; retrying (%d/%d)",
                        log_get_masked_exception_code(ex), retries, MaxIoRetries);
                    continue;
                }
                throwDriveError(ex, "GET", path);
            }
        }
    }

    #! Sends a Drive multipart upload carrying metadata and content in one request
    /** Drive's multipart upload format is a \c multipart/related body whose first part is the file metadata as
        JSON and whose second is the content.  It is assembled here rather than with a generic multipart helper
        because Drive requires the metadata part to come first and because the boundary has to be chosen so that
        it cannot occur in the content.

        @param method the HTTP method
        @param path the upload URI path
        @param metadata the file metadata
        @param content the file content
        @param mime the content MIME type

        @return the response

        @throw PART-ERROR the content MIME type is not a media type (see @ref checkMimeType())
    */
    private hash<auto> uploadMultipart(string method, string path, hash<auto> metadata, binary content,
            string mime) {
        # the content type is written to the header of the content part (qore#9094)
        GoogleDriveDataProviderBase::checkMimeType(mime);
        string boundary = "qore-drive-" + make_hex_string(get_random_bytes(16));
        # a boundary occurring in the content would corrupt the message; with 16 random bytes the probability is
        # negligible, but the check costs nothing next to the transfer and turns silent corruption into an error
        if (content.toString("ISO-8859-1").find(boundary) != -1) {
            throw "GOOGLE-DRIVE-ERROR", "internal error: the generated multipart boundary occurs in the content";
        }

        binary body = binary(sprintf("--%s\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n%s\r\n"
            "--%s\r\nContent-Type: %s\r\n\r\n", boundary, make_json(metadata), boundary, mime));
        body += content;
        body += binary(sprintf("\r\n--%s--\r\n", boundary));

        # NOTE: the raw path is required.  A body sent through the ordinary path is serialized into the client's
        # data format - so these bytes would arrive as a base64 string inside a JSON document - and the
        # Content-Type set here would have ";charset=UTF-8" appended to it, corrupting the boundary parameter
        return doRawRestCommand(method, path + "?uploadType=multipart&fields="
            + encode_url(GoogleDriveDataProviderBase::getFileFields(), True), body, {
            "Content-Type": "multipart/related; boundary=" + boundary,
        });
    }

    #! Uploads content, using a resumable upload when it is large
    /** Google recommends a resumable upload above 5 MB: a single-request upload of a large file has to be
        retried from the beginning if the connection drops, while a resumable one continues from where it
        stopped.

        @param method the HTTP method: \c "POST" to create a file, \c "PATCH" to replace one
        @param path the upload URI path
        @param metadata the file metadata
        @param content the file content
        @param mime the content MIME type

        @return the response
    */
    private hash<auto> upload(string method, string path, hash<auto> metadata, binary content, string mime) {
        if (content.size() <= ResumableThreshold) {
            return uploadMultipart(method, path, metadata, content, mime);
        }
        return uploadResumable(method, path, metadata, new BinaryInputStream(content), mime);
    }

    #! Uploads the content of an input stream through a Drive resumable upload
    /** A resumable upload is opened with the metadata, and the content is then sent in chunks; only one chunk
        is held in memory at a time, so a file larger than memory can be written.

        Drive requires every chunk except the last to be a multiple of 256 KiB, and answers each one with
        \c 308 (Resume Incomplete) until the last, which returns the file resource.

        @param method the HTTP method: \c "POST" to create a file, \c "PATCH" to replace one
        @param path the upload URI path
        @param metadata the file metadata
        @param is the stream to read the content from
        @param mime the content MIME type

        @return the response carrying the file resource

        @throw GOOGLE-DRIVE-ERROR the server did not return a resumable session URI, completes the upload before the
        last byte, does not complete it after the last byte, stores nothing of the same bytes twice, or reports a range
        that cannot be right, the session expires, or a request fails permanently or exhausts its retries
        @throw PART-ERROR the content MIME type is not a media type (see @ref checkMimeType())
    */
    private hash<auto> uploadResumable(string method, string path, hash<auto> metadata, Qore::InputStream is,
            string mime) {
        # the content type is checked before anything is read or sent (qore#9094)
        GoogleDriveDataProviderBase::checkMimeType(mime);
        binary buf = GoogleDriveDataProviderBase::readExactly(is, ResumableChunkSize);
        if (buf.size() < ResumableChunkSize) {
            # the whole file arrived within the first chunk, so a session would cost extra round trips for
            # nothing; this is also what keeps an empty stream from producing a meaningless byte range
            return uploadMultipart(method, path, metadata, buf, mime);
        }

        # the session is opened with the metadata; the content follows in its own requests
        hash<auto> start = doRestCommand(method, path + "?uploadType=resumable&fields="
            + encode_url(GoogleDriveDataProviderBase::getFileFields(), True), metadata, {
            "X-Upload-Content-Type": mime,
        });
        *string session = start.headers.location ?? start.headers.Location;
        if (!session.val()) {
            throw "GOOGLE-DRIVE-ERROR", "the resumable upload was not given a session URI by the server";
        }
        # the session URI is absolute and on the same host as the client's target, so only its path is used
        string session_path = GoogleDriveDataProviderBase::getSessionPath(session);
        # the upload ID in the query of the session URI is a capability (qore#9192)
        debug("Google Drive resumable upload session %y", http_mask_url(session_path));

        # A single byte of lookahead distinguishes a full final chunk from an intermediate one.
        int offset = 0;
        while (True) {
            *binary next = is.read(1);
            bool last = !next;
            int start_offset = offset;
            int end = offset + buf.size();
            # Drive reports the range it actually holds, and it is authoritative: continuing from our own
            # count after a short write would leave a gap, and the upload would then complete into a file of
            # the right length holding the wrong bytes.  The chunk is still in hand, so any unacknowledged
            # tail of it is simply sent again; this is also possible for the last chunk
            string total = last ? end.toString() : "*";
            int failures = 0;
            int high_water = offset;
            bool stalled = False;
            while (offset < end) {
                int before = failures;
                hash<auto> resp = sendResumableChunk(session_path, offset == start_offset ? buf
                    : buf.substr(offset - start_offset), mime, sprintf("bytes %d-%d/%s", offset, end - 1, total),
                    total, \failures);
                if (resp.status_code != ResumeIncompleteStatusCode) {
                    if (last) {
                        if (before != failures && !inlist(resp.status_code, (200, 201))) {
                            throw "GOOGLE-DRIVE-ERROR", sprintf("unexpected HTTP %d for the upload status query",
                                resp.status_code);
                        }
                        return resp;
                    }
                    # Drive cannot complete an upload whose total it has not been told, so a chunk declaring "/*"
                    # must come back as 308; a 2xx here would mean it stored the file early, and continuing would
                    # silently drop everything still to be sent
                    throw "GOOGLE-DRIVE-ERROR", sprintf("Drive answered an incomplete resumable upload chunk "
                        "with HTTP %d rather than %d; the remaining content cannot be sent", resp.status_code,
                        ResumeIncompleteStatusCode);
                }

                int ack = GoogleDriveDataProviderBase::getAcknowledgedEnd(resp, start_offset, end);
                if (ack > high_water) {
                    high_water = ack;
                    failures = 0;
                    stalled = False;
                } else if (before == failures) {
                    # A direct 308 with no progress gets one resend. A status probe after an
                    # error instead counts against the same budget as the failed request.
                    if (stalled || DataProviderRetryUtil::retriesSuppressed()) {
                        throw "GOOGLE-DRIVE-ERROR", sprintf("the resumable upload stalled at %d bytes", ack);
                    }
                    stalled = True;
                }
                offset = ack;
            }
            if (last) {
                throw "GOOGLE-DRIVE-ERROR", sprintf("Drive answered the last resumable upload chunk with HTTP %d, "
                    "although it acknowledges holding all %d bytes; the upload is not complete",
                    ResumeIncompleteStatusCode, end);
            }
            buf = next;
            GoogleDriveDataProviderBase::fillChunk(is, ResumableChunkSize, \buf);
        }
    }

    #! Sends a chunk once, then queries Drive before resending any bytes after a transient failure
    /** The generic I/O retry loop would replay the PUT without knowing whether Drive stored it.
        A failed status query must itself be retried as a query.  Both share the budget in \a failures,
        which the caller resets only when the acknowledged byte count advances.
    */
    private hash<auto> sendResumableChunk(string session_path, binary chunk, string mime, string range,
            string total, reference<int> failures) {
        on_error {
            # the exception must not give the ID of the upload
            *hash<auto> mex = Logger::MaskingLoggerWrapper::maskHandledException($1,
                    hash<auto> sub (hash<ExceptionInfo> ex) {
                return mask_upload_session_error(ex, session_path);
            });
            set_masked_chain(mex.next);
            rethrow mex.err, mex.desc, mex.arg;
        }
        bool probe = False;
        int redirect_status;
        while (True) {
            try {
                # 308 means Resume Incomplete here, not a redirect to follow.
                hash<auto> resp = rest.restDoRawRequestWithOptions("PUT", session_path, probe ? binary() : chunk, {
                    "Content-Type": mime,
                    "Content-Range": probe ? "bytes */" + total : range,
                }, {"redirect_passthru": True});
                # With error_passthru the client returns an error response instead of raising it.
                if (resp.status_code >= 300 && resp.status_code < 400 && exists resp.headers.location) {
                    redirect_status = resp.status_code;
                    break;
                }
                if (resp.status_code >= 300 && resp.status_code != ResumeIncompleteStatusCode) {
                    throw "REST-RESPONSE-ERROR", sprintf("HTTP %d", resp.status_code), resp;
                }
                return resp;
            } catch (hash<ExceptionInfo> ex) {
                if (DataProvider::WebhookDelivery::isStop(ex)) {
                    rethrow;
                }
                *hash<auto> arg = GoogleDriveDataProviderBase::getErrorArg(ex.arg);
                int status = arg.status_code ?? 0;
                if (status >= 300 && status < 400 && exists arg.headers.location) {
                    redirect_status = status;
                    break;
                }
                if (status == ResumeIncompleteStatusCode) {
                    return arg;
                }
                if (status == 404 || status == 410) {
                    throw "GOOGLE-DRIVE-ERROR", sprintf("Drive upload session expired (HTTP %d); restart the upload",
                        status);
                }
                bool retry = status ? status == 429 || (status >= 500 && status < 600)
                    : DataProviderRetryUtil::isRetriableTransportError(ex, UploadRetrySet);
                if (!retry || DataProviderRetryUtil::retriesSuppressed() || ++failures >= MaxIoRetries) {
                    throwDriveError(ex, "PUT", "resumable upload");
                }
                *int delay = GoogleDriveDataProviderBase::uploadRetryAfter(arg.headers);
                if (exists delay) {
                    sleep(delay);
                } else {
                    DataProviderRetryUtil::waitTransportRetry(number(1 << failures));
                }
                probe = True;
            }
        }
        # Raise outside the catch so the original response cannot appear in the exception chain.
        throw "REST-RESPONSE-ERROR", sprintf("HTTP %d redirect refused. The app may have acted.", redirect_status),
            {"status_code": redirect_status};
    }

    private:internal {
        #! Refuse longer waits instead of retrying before the server allows it
        const MaxUploadWaitSeconds = 300;

        const UploadRetrySet = RetrySet + {
            "SOCKET-TIMEOUT": True,
            "SOCKET-SEND-ERROR": True,
            "SOCKET-RECV-ERROR": True,
            "SOCKET-CONNECT-ERROR": True,
            "HTTPCLIENT-RECEIVE-ERROR": True,
            "HTTPCLIENT-STREAM-CLOSED": True,
            "HTTPCLIENT-TIMEOUT": True,
            "HTTP-CLIENT-TIMEOUT": True,
            "HTTP-CLIENT-CONNECT-ERROR": True,
            "HTTPCLIENT-CONNECT-ERROR": True,
            "HTTP2-CONNECTION-CLOSED": True,
            "HTTP3-CONNECTION-CLOSED": True,
        };
    }

    #! Return a bounded server delay in seconds or nothing for the normal transport backoff
    private static *int uploadRetryAfter(*hash<auto> headers) {
        auto value = headers."retry-after" ?? headers."Retry-After";
        if (value.typeCode() != NT_STRING) {
            return;
        }
        string header = trim(value);
        int delay;
        if (header =~ /^[0-9]+$/) {
            # Avoid converting an unbounded decimal value to a machine integer.
            header =~ s/^0+//;
            delay = header.size() > 9 ? MaxUploadWaitSeconds + 1 : header.toInt();
        } else if (header =~ /GMT$/i) {
            try {
                delay = max(0, (date(header) - now_us()).durationSeconds() + 1);
            } catch () {
                return;
            }
        } else {
            return;
        }
        if (delay > MaxUploadWaitSeconds) {
            throw "GOOGLE-DRIVE-ERROR", sprintf("Drive Retry-After exceeds the %d second upload wait limit",
                MaxUploadWaitSeconds);
        }
        return delay;
    }

    #! Returns the end offset that Drive acknowledges holding after a chunk
    /** Drive reports what it holds in a \c Range header of the form \c "bytes=0-<end>", where \c end is
        inclusive.  The header is absent when Drive holds nothing yet.

        @param resp the 308 response to a chunk
        @param offset the start of the chunk still in memory
        @param end the offset just past the chunk that was sent

        @return the offset just past the last byte Drive acknowledges holding, from \a offset to \a end

        @throw GOOGLE-DRIVE-ERROR the header is not a range that starts with the first byte, or Drive reports
        fewer bytes than the start of the buffered chunk or more than were sent
    */
    static int getAcknowledgedEnd(hash<auto> resp, int offset, int end) {
        *string range = resp.headers.range ?? resp.headers.Range;
        if (!exists range) {
            if (offset) {
                throw "GOOGLE-DRIVE-ERROR", sprintf("Drive holds no bytes but the buffered chunk starts at %d; "
                    "restart the upload", offset);
            }
            return 0;
        }
        *string last_byte = (range =~ x/\A(?:bytes=)?0-(\d{1,18})\z/)[0];
        if (!exists last_byte) {
            throw "GOOGLE-DRIVE-ERROR", "Drive answered a resumable upload chunk with a Range header that is not a "
                "range of bytes from the start of the file";
        }
        # the range is inclusive and always starts at 0, so the byte count is the end plus one
        int ack = last_byte.toInt() + 1;
        if (ack < offset || ack > end) {
            throw "GOOGLE-DRIVE-ERROR", sprintf("Drive holds %d bytes of a resumable upload; the buffered "
                "chunk starts at %d and ends before %d", ack, offset, end);
        }
        return ack;
    }

    #! Returns the path and query of a resumable session URI
    /** The server returns an absolute URI; the client already targets that host, so only the path is used.

        @param session the session URI

        @return the path with its query arguments
    */
    static string getSessionPath(string session) {
        hash<UrlInfo> u = parse_url(session);
        return u.path ?? session;
    }

    #! Reads exactly the given number of bytes from a stream, or fewer if the stream ends first
    /** A stream read may return fewer bytes than asked for without being at the end, so a single read cannot
        be used to decide that the content is finished; that decision ends the upload, and getting it wrong
        would truncate the file.

        @param is the stream to read from
        @param n the number of bytes wanted

        @return the bytes read; shorter than \a n only when the stream ended
    */
    static binary readExactly(Qore::InputStream is, int n) {
        binary rv = binary();
        GoogleDriveDataProviderBase::fillChunk(is, n, \rv);
        return rv;
    }

    #! Fill the current chunk, including any byte read ahead, until it is full or the stream ends
    private static fillChunk(Qore::InputStream is, int n, reference<binary> buf) {
        while (buf.size() < n) {
            *binary part = is.read(n - buf.size());
            if (!part) {
                break;
            }
            buf += part;
        }
    }

    #! Returns the binary content of a FileDataType value
    /** The content is declared as base64 but may already have been decoded upstream, so both forms are accepted

        @param file the file value

        @return the content as binary
    */
    static binary getFileContent(hash<auto> file) {
        if (file.content.typeCode() == NT_BINARY) {
            return file.content;
        }
        return parse_base64_string(file.content.toString());
    }

    #! Checks that the MIME type of uploaded content is a media type
    /** The value is written to the header of the content part of a multipart upload, or to the
        \c X-Upload-Content-Type header of a resumable upload, so a value with a line break could add a header
        or put text before the content

        @param mime the MIME type: a <tt>type/subtype</tt> media type made of token characters, optionally followed
        by parameters after a \c ";"

        @throw PART-ERROR the value contains a NUL, CR or LF character, or is not a media type

        @since GoogleDriveDataProvider 1.0
    */
    static checkMimeType(string mime) {
        check_line_text(mime, "Google Drive upload content type", "PART-ERROR");
        if (mime !~ /^[-!#$%&'*+.^_`|~0-9A-Za-z]+\/[-!#$%&'*+.^_`|~0-9A-Za-z]+[ \t]*(;.*)?\z/) {
            throw "PART-ERROR", sprintf("Google Drive upload content type %y is not a media type "
                "(type/subtype[; parameters])", mime);
        }
    }

    #! Returns the MIME type to store with a file
    /** @param file the file value
        @param name the name the file will be stored under

        @return the MIME type carried by the file, or one inferred from the name

        @note \c "auto" is the @ref DataProvider::FileDataType "FileDataType" placeholder meaning "work it out
        from the name", so it is treated as absent rather than sent literally
    */
    static string getMimeType(hash<auto> file, string name) {
        if (file.mime_type.val() && file.mime_type != "auto") {
            return file.mime_type;
        }
        return get_mime_type_from_ext(name) ?? MimeTypeOctetStream;
    }

    #! Returns the standard file metadata field list for a Drive request
    /** Drive returns only \c id, \c name, and \c mimeType unless the fields wanted are named explicitly, so
        every request that reads metadata has to ask for the rest
    */
    static string getFileFields() {
        return "id,name,mimeType,size,createdTime,modifiedTime,parents,webViewLink,webContentLink,trashed,"
            "description,md5Checksum,shortcutDetails,driveId";
    }

    #! Converts a Drive file resource into this module's file representation
    /** @param f the Drive file resource

        @return the file metadata in this module's representation
    */
    static hash<auto> getFileInfo(hash<auto> f) {
        return {
            "id": f.id,
            "name": f.name,
            "mime_type": f.mimeType,
            # Drive reports the size as a string, and omits it entirely for folders and Google-native documents
            "size": f.size.val() ? f.size.toInt() : NOTHING,
            "created": f.createdTime.val() ? date(f.createdTime) : NOTHING,
            "modified": f.modifiedTime.val() ? date(f.modifiedTime) : NOTHING,
            "parents": f.parents,
            "web_view_link": f.webViewLink,
            "web_content_link": f.webContentLink,
            "trashed": f.trashed ?? False,
            "description": f.description,
            "md5": f.md5Checksum,
            # absent for an item in the user's own "My Drive"; present only for shared-drive content
            "drive_id": f.driveId,
            "shortcut_target_id": f.shortcutDetails.targetId,
            "shortcut_target_mime_type": f.shortcutDetails.targetMimeType,
            "is_folder": f.mimeType == FolderMimeType,
            "is_shortcut": f.mimeType == ShortcutMimeType,
            "is_google_doc": f.mimeType =~ /^application\/vnd\.google-apps\./
                && f.mimeType != FolderMimeType,
        };
    }
}

#! Reads a Google Drive file with non-blocking I/O
/** A Drive read is two requests rather than one whenever the caller has not named an export format: the file
    metadata decides whether the file has byte content at all.  Both are polled here, so that no part of the
    read blocks the calling thread.

    Why the metadata request is not skipped: a Google-native document (a Doc, a Sheet, a Slide) has no byte
    content of its own, and asking Drive for it answers with the API's generic *"Only files with binary content
    can be downloaded"*, which names neither the file nor what to do about it.  The blocking read looks the
    file up first so that it can say precisely what is wrong and which option fixes it, and a poller that
    dropped that check would regress the error just as the caller most needs it.
*/
public class GoogleDrivePollOperation inherits Qore::AbstractPollOperation<auto> {
    public {
        #! Waiting for the file metadata that decides whether the file can be downloaded
        const string SPS_METADATA = "metadata";
        #! Waiting for the file content
        const string SPS_CONTENT = "content";
        #! Complete
        const string SPS_COMPLETE = "complete";
    }

    private {
        #! The client the requests are made with
        RestClientIo::RestClientIo rest;

        #! The current request
        Qore::AbstractPollOperation op;

        #! The Drive file ID
        string file_id;

        #! The format to export a Google-native document to, if any
        *string export_mime_type;

        #! The current state
        string state;

        #! The path of the current request, for error reporting
        string path;

        #! I/O errors retried so far, on the current request
        int retries = 0;

        #! The content, once read
        *binary output;
    }

    #! Creates the object and prepares the first request
    /** @param rest the client to make the requests with
        @param file_id the Drive file ID
        @param export_mime_type the format to export a Google-native document to, if any
    */
    constructor(RestClientIo::RestClientIo rest, string file_id, *string export_mime_type) {
        self.rest = rest;
        self.file_id = file_id;
        self.export_mime_type = export_mime_type;
        if (export_mime_type.val()) {
            # an export names the format outright, so there is nothing the metadata would decide
            state = SPS_CONTENT;
            path = sprintf("/drive/v3/files/%s/export?mimeType=%s", encode_url(file_id, True),
                encode_url(export_mime_type, True));
        } else {
            state = SPS_METADATA;
            path = sprintf("/drive/v3/files/%s?fields=%s", encode_url(file_id, True),
                encode_url(GoogleDriveDataProviderBase::getFileFields(), True));
        }
        op = startRequest(False);
    }

    #! Returns a description of what the operation is trying to do
    string getGoal() {
        return sprintf("Google Drive read %y", file_id);
    }

    #! Returns the state of the operation
    string getState() {
        return state;
    }

    #! Returns @ref True when the content has been read
    bool goalReached() {
        return state == SPS_COMPLETE;
    }

    #! Advances the read, moving from the metadata request to the content request when the first completes
    /** @return the socket poll descriptor to wait on, or @ref nothing when there is nothing to wait for

        @throw GOOGLE-DRIVE-ERROR the request failed, or the file is a Google-native document and no export
        format was given
    */
    *hash<SocketPollInfo> continuePoll() {
        while (True) {
            *hash<SocketPollInfo> rv;
            try {
                rv = op.continuePoll();
            } catch (hash<ExceptionInfo> ex) {
                if (DataProviderRetryUtil::isRetriableTransportError(ex, GoogleDriveDataProviderBase::RetrySet)
                        && retries < GoogleDriveDataProviderBase::MaxIoRetries) {
                    ++retries;
                    # a poll operation cannot be rewound, so the retry is a new request
                    op = startRequest(True);
                    continue;
                }
                GoogleDriveDataProviderBase::throwDriveError(ex, "GET", path);
            }
            if (rv) {
                return rv;
            }
            if (!op.goalReached()) {
                # nothing to wait for and not finished: let the caller poll again
                return NOTHING;
            }
            if (state == SPS_CONTENT) {
                output = GoogleDrivePollOperation::forceBinary(op.getOutput().body);
                state = SPS_COMPLETE;
                return NOTHING;
            }

            # the metadata arrived; decide whether there is any content to read
            hash<auto> meta = GoogleDriveDataProviderBase::getFileInfo(op.getOutput().body);
            if (meta.is_google_doc) {
                throw "GOOGLE-DRIVE-ERROR", sprintf("file %y (%y) is a Google-native document of type %y, "
                    "which has no byte content of its own; set the \"export_mime_type\" location option to a "
                    "format to convert it to", meta.name, file_id, meta.mime_type);
            }
            state = SPS_CONTENT;
            path = sprintf("/drive/v3/files/%s?alt=media", encode_url(file_id, True));
            retries = 0;
            op = startRequest(True);
        }
    }

    #! Returns the file content
    /** @return the content as a binary; a file stored empty reads back as an empty binary rather than as
        @ref nothing, so that a caller can tell "empty" from "not read"
    */
    auto getOutput() {
        return output ?? binary();
    }

    #! Aborts the request in flight
    abort() {
        op.abort();
    }

    #! Starts the request for the current state
    /** @param started @ref True when an earlier request in this operation has already ensured the OAuth2
        token; every request after the first is issued from inside @ref continuePoll(), which may be running
        on an async-I/O \c continuePoll worker, and a synchronous token refresh on that thread raises
        \c SOCKET-SYNC-ON-IO-THREAD-ERROR
    */
    private Qore::AbstractPollOperation startRequest(bool started) {
        # NOTE: "Accept: */*"; without it the client asks for its own data format and Drive answers a content
        # download with a JSON error rather than with the bytes
        # the metadata is an answer of the API; the content is returned as sent, as its content type is that of the file
        return rest.startPollRequestWithOptions("GET", path, NOTHING, {"Accept": "*/*"},
            state == SPS_CONTENT ? {"raw_response": True} : NOTHING, started);
    }

    #! Returns a response body as binary, whatever form the client deserialized it into
    static binary forceBinary(auto body) {
        if (!exists body) {
            return binary();
        }
        return body.typeCode() == NT_BINARY ? body : binary(body.toString());
    }
}
}
