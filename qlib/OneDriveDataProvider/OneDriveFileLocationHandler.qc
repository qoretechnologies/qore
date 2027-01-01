# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OneDriveFileLocationHandler class definition

/* OneDriveFileLocationHandler.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Native file location handler for Microsoft OneDrive connections
/** Returned by \c OneDriveRestClient::OneDriveRestConnection::getFileLocationHandler(), so that a \c "conn://"
    location naming a OneDrive connection transfers files directly as streams rather than buffering the whole file
    in memory.

    - **Reading** issues a fresh \c GET \c /content request via
      @ref RestClientIo::RestClientIo::restDoRawRequestInputStream() "restDoRawRequestInputStream()", following
      Microsoft Graph's \c 302 redirect to the short-lived pre-authenticated storage URL while stripping the
      \c Authorization header on the cross-origin redirect.  Download URLs are never cached, so they do not expire
      between lookup and transfer.
    - **Writing** sends files that fit within one upload chunk (3.2 MiB by default, within Microsoft Graph's 4 MiB
      simple upload limit) in a single \c PUT \c /content request, and larger or streamed files through a Microsoft
      Graph upload session (\c createUploadSession), sending 320 KiB-aligned chunks with \c Content-Range to the
      pre-authenticated \c uploadUrl without any \c Authorization header.
    - **Temporary spool file for unknown-size streams**: Microsoft Graph upload sessions require the exact total size
      in \c Content-Range on every chunk.  When writing through @ref getOutputStream() without the \c size option and
      the stream exceeds the simple upload threshold, data is spooled to a private (\c 0600) temporary file bounded
      by \c max_spool_size (100 MiB by default).  Code running without the \c FILESYSTEM functional domain will fail
      with a domain error once the simple upload threshold is exceeded unless the caller supplies \c size.
    - **Chunk retry semantics**: if a chunk is received by Microsoft Graph but the response is lost, resending the
      same range returns HTTP 416 (\c Requested Range Not Satisfiable), which is raised as an error rather than
      producing a corrupt file.
*/
public class OneDriveFileLocationHandler inherits FileLocationHandler::AbstractFileLocationHandler {
    public {
        #! Required chunk alignment multiple for Microsoft Graph upload sessions (320 KiB)
        /** @see https://learn.microsoft.com/en-us/graph/api/driveitem-createuploadsession
        */
        const UploadChunkMultiple = 320 * 1024;

        #! Default upload session chunk size (3.2 MiB, exact multiple of 320 KiB)
        const DefaultUploadChunkSize = 10 * UploadChunkMultiple;

        #! Maximum size sent in a single simple PUT /content request (3.2 MiB, within Graph's 4 MiB simple limit)
        const SimpleUploadThreshold = DefaultUploadChunkSize;

        #! Default upper bound for spooling unknown-size streams to a temporary file (100 MiB)
        const DefaultMaxSpoolSize = 100 * 1024 * 1024;

        #! Maximum consecutive 202 responses making no progress before aborting an upload session
        /** @see https://learn.microsoft.com/en-us/graph/api/resources/uploadsession
        */
        const MaxNoProgressRetries = 3;

        #! Common options accepted for both reads and writes
        const CommonLocationOpts = {
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "character encoding for text reads and writes",
            },
        };

        #! Read-only options accepted by this handler
        const ReadLocationOpts = CommonLocationOpts + {
            "item_id": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "a Microsoft Graph drive item ID to read instead of addressing by path",
            },
            "encoding_errors": EncodingErrorsOption,
        };

        #! Write-only options accepted by this handler (item_id is not accepted for writes)
        const WriteLocationOpts = CommonLocationOpts + {
            "conflict_behavior": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "conflict behavior for uploads ('replace', 'rename', or 'fail'; default 'replace')",
            },
            "content_type": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "MIME content type for simple uploads",
            },
            "size": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "exact total byte size of a streamed upload; when supplied, uploads stream directly to the "
                    "upload session without creating a temporary spool file",
            },
            "max_spool_size": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "maximum bytes allowed in the temporary spool file for unknown-size streamed uploads "
                    "(default 100 MiB)",
            },
        };

        #! All options documented on this handler (backwards-compatible union)
        const LocationOpts = ReadLocationOpts + WriteLocationOpts;
    }

    private {
        #! The connection's async REST client
        RestClientIo::RestClientIo rest;

        #! Chunk size for upload sessions (positive multiple of UploadChunkMultiple)
        int upload_chunk_size = DefaultUploadChunkSize;

        #! Maximum temporary spool file size in bytes
        int max_spool_size = DefaultMaxSpoolSize;
    }

    #! Creates the handler from a OneDrive/Graph REST client
    constructor(RestClientIo::RestClientIo rest) {
        self.rest = rest;
    }

    #! Sets the upload session chunk size (must be a positive multiple of 320 KiB)
    setUploadChunkSize(int size) {
        if (size <= 0 || (size % UploadChunkMultiple) != 0) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk size %d must be a positive multiple of "
                "%d bytes", size, UploadChunkMultiple);
        }
        upload_chunk_size = size;
    }

    #! Sets the maximum temporary spool file size in bytes for unknown-size streamed uploads
    setMaxSpoolSize(int size) {
        if (size <= 0) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("max_spool_size %d must be a positive integer", size);
        }
        max_spool_size = size;
    }

    #! Resolves the Graph drive base path and item path/ID for a location
    /** Overridden by \c SharePointFileLocationHandler to select a document library (\c "drives/{drive-id}").
    */
    private hash<auto> resolveTarget(string location, *hash<auto> opts) {
        return {
            "drive_base": "me/drive",
            "path": location,
            "item_id": opts.item_id,
        };
    }

    #! Builds the \c /content endpoint path for reading a file
    private string getContentPath(hash<auto> target) {
        if (target.item_id.val()) {
            return target.drive_base + "/items/"
                + OneDriveDataProviderBase::getItemIdPathSegment(target.item_id) + "/content";
        }
        return target.drive_base + "/root:"
            + OneDriveDataProviderBase::getItemPathSegments(target.path, True) + "/content";
    }

    #! Retrieves a text file from the given location
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        string str = getBinaryFileImpl(scheme, location, opts).toString(opts.encoding ?? "UTF-8");
        return AbstractFileLocationHandler::checkTextEncoding(AbstractFileLocationHandler::forceEncoding(str,
            opts.encoding), opts.encoding_errors, sprintf("OneDrive file location %y", location));
    }

    #! Retrieves a binary file from the given location
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        Qore::InputStream is = getBinaryStreamImpl(scheme, location, opts);
        binary rv = binary();
        while (*binary b = is.read(64 * 1024)) {
            rv += b;
        }
        return rv;
    }

    #! Returns a poll operation that downloads the file's content
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<auto> target = resolveTarget(location, opts);
        return new OneDrivePollOperation(rest, getContentPath(target));
    }

    #! Returns a stream reader for the file's data at the given location
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        return new StreamReader(getBinaryStreamImpl(scheme, location, opts), opts.encoding, opts.encoding_errors);
    }

    #! Returns an input stream that reads the file's data incrementally as it is received
    /** Issues a fresh \c GET \c /content request; Microsoft Graph responds with a \c 302 redirect to a
        pre-authenticated storage URL on another host, which
        @ref RestClientIo::RestClientIo::restDoRawRequestInputStream()
        "restDoRawRequestInputStream()" follows while stripping the \c Authorization header.

        @note
        - response status (including expired/forbidden download URLs) is checked before the stream is returned
        - a network or transfer error occurring after the headers are received is raised while reading the stream
        - an open stream holds a connection or stream slot in the client's connection pool until it is read to
          EOF or destroyed (which cancels the transfer)
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> target = resolveTarget(location, opts);
        string path = getContentPath(target);
        return rest.restDoRawRequestInputStream("GET", path, NOTHING, {"Accept": "*/*"}).stream;
    }

    #! Writes data to a file at the given location
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        if (opts.item_id.val()) {
            throw "LOCATION-ERROR", "the 'item_id' option is only supported for reading, not writing";
        }
        if (opts.encoding && contents.typeCode() == NT_STRING && opts.encoding != contents.encoding()) {
            contents = convert_encoding(contents, opts.encoding);
        }
        hash<auto> target = resolveTarget(location, opts);
        binary bin = binary(contents);
        uploadStream(target, new BinaryInputStream(bin), opts, bin.size());
    }

    #! Returns an output stream that uploads what is written to it
    /** Small uploads that fit within one upload chunk (3.2 MiB by default) use a single \c PUT \c /content request;
        larger uploads use a Microsoft Graph upload session with 320 KiB-aligned chunks sent to the pre-authenticated
        \c uploadUrl without any \c Authorization header.
    */
    private FileLocationHandler::OutputStreamWrapper getOutputStreamImpl(string scheme, string location,
            *hash<auto> opts) {
        if (opts.item_id.val()) {
            throw "LOCATION-ERROR", "the 'item_id' option is only supported for reading, not writing";
        }
        hash<auto> target = resolveTarget(location, opts);
        *int known_size = opts.size;
        if (exists known_size && known_size < 0) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("size option %d must be non-negative", known_size);
        }
        UrlParseMode url_mode = get_url_parse_mode();
        return FileLocationHandler::OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            call_with_url_parse_mode_floor(url_mode, sub () {
                uploadStream(target, is, opts, known_size);
            });
        });
    }

    #! Gets supported read options
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return ReadLocationOpts;
    }

    #! Gets supported write options
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return WriteLocationOpts;
    }

    #! Validates conflict_behavior against Microsoft Graph's allowed values
    private static *string validateConflictBehavior(*string behavior) {
        if (!behavior.val()) {
            return NOTHING;
        }
        switch (behavior) {
            case "rename":
            case "replace":
            case "fail":
                return behavior;
            default:
                throw "ONEDRIVE-UPLOAD-ERROR", sprintf("conflict_behavior %y is unknown; expecting 'rename', "
                    "'replace' or 'fail'", behavior);
        }
    }

    #! Creates an unauthenticated REST client for the pre-authenticated uploadUrl
    /** Mirrors \c LinkedInDataProviderBase::getUploadClient(): inherits the connection manager (proxy, timeouts,
        TLS settings appropriate for the upload origin) and the caller's URL path mask, while sending no
        \c Authorization header.
    */
    private RestClientIo::RestClientIo getUploadClient(string origin) {
        return new RestClientIo::RestClientIo({
            "url": origin,
            "data": "json",
            "allow_any_response": True,
            "url_path_mask_source": rest,
        } + rest.getTlsOptionsForUrl(origin), getUploadManager(origin));
    }

    #! Returns the connection manager for the upload origin (preserving proxy, timeouts, and per-origin TLS)
    private HttpClientIo::HttpClientConnectionManager getUploadManager(string origin) {
        HttpClientIo::HttpClientConnectionManager mgr = rest.getConnectionManager();
        hash<auto> mgr_tls = mgr.getTlsOptions();
        hash<auto> origin_tls = RestClient::rest_tls_options_for_url(mgr_tls, rest.getUrl(), origin);
        return origin_tls == mgr_tls ? mgr : mgr.copyWithTlsOptions(origin_tls);
    }

    #! Validates an uploadUrl returned by createUploadSession against the connection URL
    /** Refuses an insecure \c http uploadUrl when the connection uses \c https, and returns the parsed
        \c origin and \c path (preserving any query string).
    */
    static hash<auto> validateUploadUrl(string upload_url, string conn_url) {
        hash<auto> parsed = parse_url(upload_url);
        if (!parsed.protocol.val() || !parsed.host.val()) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("invalid uploadUrl %y returned by createUploadSession",
                mask_diagnostic_url(upload_url));
        }
        hash<auto> own = parse_url(conn_url);
        if ((own.protocol ?? "").lwr() == "https" && parsed.protocol.lwr() != "https") {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("refusing insecure %s uploadUrl %y for an https connection",
                get_masked_url_scheme(parsed.protocol), mask_diagnostic_url(upload_url));
        }
        return {
            "origin": sprintf("%s://%s%s", parsed.protocol, parsed.host,
                parsed.port ? sprintf(":%d", parsed.port) : ""),
            "path": parsed.path ?? "/",
        };
    }

    #! Parses the first start offset from Microsoft Graph's nextExpectedRanges array
    /** @see https://learn.microsoft.com/en-us/graph/api/resources/uploadsession
    */
    private static int parseNextExpectedOffset(hash<auto> resp, int offset, int end, int total_size, string path) {
        auto ranges = resp.body.typeCode() == NT_HASH ? resp.body.nextExpectedRanges : NOTHING;
        if (ranges.typeCode() != NT_LIST || !ranges.size() || ranges[0].typeCode() != NT_STRING) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk for %y returned HTTP 202 with missing or "
                "invalid nextExpectedRanges", path);
        }
        *string start_str = (ranges[0] =~ x/^(\d{1,18})-(?:\d{1,18})?$/)[0];
        if (!exists start_str) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk for %y returned HTTP 202 with unparseable "
                "nextExpectedRanges entry %y", path, ranges[0]);
        }
        int next_offset = start_str.toInt();
        if (next_offset < offset || next_offset > end || next_offset >= total_size) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk for %y returned HTTP 202 with out-of-range "
                "nextExpectedRanges offset %d (expected %d..%d, total %d)", path, next_offset, offset,
                min(end, total_size - 1), total_size);
        }
        return next_offset;
    }

    #! Uploads data from an InputStream using simple upload when small or a Graph upload session when larger
    private uploadStream(hash<auto> target, Qore::InputStream is, *hash<auto> opts, *int known_total) {
        *string conflict = OneDriveFileLocationHandler::validateConflictBehavior(opts.conflict_behavior);
        int spool_limit = opts.max_spool_size ?? max_spool_size;
        if (spool_limit <= 0) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("max_spool_size %d must be a positive integer", spool_limit);
        }

        string encoded_path = OneDriveDataProviderBase::getItemPathSegments(target.path, True);
        string content_type = opts.content_type.val() && opts.content_type != "auto"
            ? opts.content_type
            : (get_mime_type_from_ext(target.path) ?? MimeTypeOctetStream);

        int chunk_size = upload_chunk_size;
        int simple_limit = min(SimpleUploadThreshold, chunk_size);
        binary first = readExact(is, simple_limit);
        *binary peek_next = first.size() == simple_limit ? is.read(1) : NOTHING;

        # Simple single-request upload when entire file fits within simple_limit
        if (!exists peek_next) {
            if (exists known_total && first.size() != known_total) {
                throw "ONEDRIVE-UPLOAD-ERROR", sprintf("stream for %y ended after %d bytes, expected %d bytes",
                    target.path, first.size(), known_total);
            }
            string path = target.drive_base + "/root:" + encoded_path + "/content";
            if (conflict.val()) {
                path += "?@microsoft.graph.conflictBehavior=" + conflict;
            }
            rest.restDoRawRequestWithOptions("PUT", path, first, {"Content-Type": content_type});
            return;
        }

        # Microsoft Graph upload sessions require the exact total size in Content-Range on every chunk.
        # If total size is unknown (streaming OutputStreamWrapper without size option), spool to a private
        # FsUtil::TmpFile so RAM stays O(chunk_size) and cleanup bypasses caller sandbox checks and cancellation.
        *FsUtil::TmpFile tmp;
        *Qore::InputStream src_stream;
        int total_size;
        on_exit {
            defer_thread_cancel(sub () {
                remove src_stream;
                remove tmp;
            });
        }
        if (exists known_total && known_total >= 0) {
            total_size = known_total;
            src_stream = is;
        } else {
            tmp = new FsUtil::TmpFile("qore-onedrive-upload-");
            tmp.file.write(first);
            total_size = first.size();
            if (exists peek_next) {
                total_size += peek_next.size();
                if (total_size > spool_limit) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("streamed upload of %y exceeded max_spool_size of %d bytes",
                        target.path, spool_limit);
                }
                tmp.file.write(peek_next);
            }
            while (*binary b = is.read(64 * 1024)) {
                total_size += b.size();
                if (total_size > spool_limit) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("streamed upload of %y exceeded max_spool_size of %d bytes",
                        target.path, spool_limit);
                }
                tmp.file.write(b);
            }
            tmp.file.close();
            first = binary();
            remove peek_next;
            src_stream = new FileInputStream(tmp.path);
        }

        # 1. Create upload session (authenticated with Bearer token on Graph host)
        string session_path = target.drive_base + "/root:" + encoded_path + "/createUploadSession";
        hash<auto> session_body = {
            "item": {
                "@microsoft.graph.conflictBehavior": conflict ?? "replace",
            },
        };
        hash<auto> sess_resp = rest.restPost(session_path, session_body);
        *string upload_url = sess_resp.body.uploadUrl;
        if (!upload_url.val()) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("createUploadSession for %y returned no uploadUrl", target.path);
        }

        # 2. Validate uploadUrl, create unauthenticated client, and stream 320 KiB-aligned chunks inside try so any
        # error after session creation triggers best-effort unauthenticated DELETE cleanup
        *RestClientIo::RestClientIo upload_client;
        *string upload_path;
        try {
            hash<auto> up = OneDriveFileLocationHandler::validateUploadUrl(upload_url, rest.getUrl());
            upload_path = up.path;
            upload_client = getUploadClient(up.origin);

            # Pre-buffered bytes (from initial read or partial-chunk rewind)
            binary pending = binary();
            if (first.size()) {
                pending += remove first;
            }
            if (exists peek_next) {
                pending += remove peek_next;
            }

            int offset = 0;
            int no_progress = 0;
            bool checked_eof = False;
            while (offset < total_size) {
                int want = min(chunk_size, total_size - offset);
                if (pending.size() < want) {
                    pending += readExact(src_stream, want - pending.size());
                }
                if (!pending.size() || (offset + pending.size() < offset + want)) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("unexpected EOF while uploading %y at offset %d/%d",
                        target.path, offset + pending.size(), total_size);
                }
                binary chunk;
                if (pending.size() > want) {
                    chunk = pending.substr(0, want);
                    pending = pending.substr(want);
                } else {
                    chunk = remove pending;
                    pending = binary();
                }

                int end = offset + chunk.size();
                # When the caller declared an exact size, verify no trailing bytes exist BEFORE sending the
                # final chunk so a size mismatch cancels the session rather than committing a truncated file
                if (exists known_total && end == total_size && !checked_eof) {
                    checked_eof = True;
                    if (pending.size() || exists src_stream.read(1)) {
                        throw "ONEDRIVE-UPLOAD-ERROR", sprintf("stream for %y exceeded declared size of %d bytes",
                            target.path, total_size);
                    }
                }

                string range = sprintf("bytes %d-%d/%d", offset, end - 1, total_size);
                hash<auto> put_resp = upload_client.restDoRawRequestWithOptions("PUT", upload_path, chunk, {
                    "Content-Type": MimeTypeOctetStream,
                    "Content-Range": range,
                }, {"redirect_passthru": True});

                if (put_resp.status_code == 200 || put_resp.status_code == 201) {
                    if (end < total_size) {
                        throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session for %y completed early with HTTP %d "
                            "at %d/%d bytes", target.path, put_resp.status_code, end, total_size);
                    }
                    return;
                }
                if (put_resp.status_code == 202) {
                    # 202 Accepted means the upload is NOT finished yet (even on the last chunk);
                    # parse nextExpectedRanges and resend any unaccepted tail
                    int next_offset = OneDriveFileLocationHandler::parseNextExpectedOffset(
                        put_resp, offset, end, total_size, target.path);
                    if (next_offset == offset) {
                        if (++no_progress >= MaxNoProgressRetries) {
                            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session for %y made no progress after %d "
                                "consecutive 202 responses at offset %d", target.path, no_progress, offset);
                        }
                    } else {
                        no_progress = 0;
                    }
                    if (next_offset < end) {
                        pending = chunk.substr(next_offset - offset) + pending;
                    }
                    offset = next_offset;
                    continue;
                }
                throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk %s for %y returned unexpected HTTP %d",
                    range, target.path, put_resp.status_code);
            }
        } catch (hash<ExceptionInfo> ex) {
            # Best-effort unauthenticated cancel of incomplete upload session (deferred so cleanup completes)
            if (upload_client && upload_path.val()) {
                defer_thread_cancel(sub () {
                    try {
                        upload_client.restDoRawRequestWithOptions("DELETE", upload_path, NOTHING, NOTHING,
                            {"error_passthru": True});
                    } catch () {
                    }
                });
            }
            rethrow;
        }
    }

    private binary readExact(Qore::InputStream is, int target) {
        binary buf = binary();
        while (buf.size() < target) {
            *binary b = is.read(target - buf.size());
            if (!exists b || !b.size()) {
                break;
            }
            buf += b;
        }
        return buf;
    }
}

#! Poll operation that downloads a OneDrive or SharePoint file and returns its raw binary body
public class OneDrivePollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        Qore::AbstractPollOperation op;
        string path;
    }

    constructor(RestClientIo::RestClientIo rest, string path) {
        self.path = path;
        op = rest.startPollRawRequest("GET", path, NOTHING, {"Accept": "*/*"});
    }

    string getGoal() {
        return sprintf("OneDrive GET %s", path);
    }

    string getState() {
        return op.getState();
    }

    bool goalReached() {
        return op.goalReached();
    }

    *hash<SocketPollInfo> continuePoll() {
        return op.continuePoll();
    }

    auto getOutput() {
        auto body = op.getOutput().body;
        return exists body ? binary(body) : binary();
    }

    abort() {
        op.abort();
    }
}
}
