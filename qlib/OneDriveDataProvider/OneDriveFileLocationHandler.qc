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
    - **Writing** sends files up to 4 MiB in a single \c PUT \c /content request, and larger or streamed files
      through a Microsoft Graph upload session (\c createUploadSession), sending 320 KiB-aligned chunks with
      \c Content-Range to the pre-authenticated \c uploadUrl without any \c Authorization header.
*/
public class OneDriveFileLocationHandler inherits FileLocationHandler::AbstractFileLocationHandler {
    public {
        #! Microsoft Graph simple upload threshold (4 MiB)
        const SimpleUploadThreshold = 4 * 1024 * 1024;

        #! Required chunk alignment multiple for Microsoft Graph upload sessions (320 KiB)
        const UploadChunkMultiple = 320 * 1024;

        #! Default upload session chunk size (3.2 MiB, exact multiple of 320 KiB)
        const DefaultUploadChunkSize = 10 * UploadChunkMultiple;

        #! Location options accepted by this handler
        const LocationOpts = {
            "item_id": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "a Microsoft Graph drive item ID to read instead of addressing by path",
            },
            "conflict_behavior": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "conflict behavior for upload sessions ('replace', 'rename', or 'fail'; default 'replace')",
            },
            "content_type": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "MIME content type for simple uploads",
            },
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "character encoding for text reads and writes",
            },
        };
    }

    private {
        #! The connection's async REST client
        RestClientIo::RestClientIo rest;

        #! Chunk size for upload sessions (positive multiple of UploadChunkMultiple)
        int upload_chunk_size = DefaultUploadChunkSize;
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
        pre-authenticated storage URL on another host, which @ref RestClientIo::RestClientIo::restDoRawRequestInputStream()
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
        if (opts.encoding && contents.typeCode() == NT_STRING && opts.encoding != contents.encoding()) {
            contents = convert_encoding(contents, opts.encoding);
        }
        hash<auto> target = resolveTarget(location, opts);
        uploadStream(target, new BinaryInputStream(binary(contents)), opts, binary(contents).size());
    }

    #! Returns an output stream that uploads what is written to it
    /** Small uploads (up to 4 MiB) use a single \c PUT \c /content request; larger uploads use a Microsoft Graph
        upload session with 320 KiB-aligned chunks sent to the pre-authenticated \c uploadUrl without any
        \c Authorization header.
    */
    private FileLocationHandler::OutputStreamWrapper getOutputStreamImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<auto> target = resolveTarget(location, opts);
        UrlParseMode url_mode = get_url_parse_mode();
        return FileLocationHandler::OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            call_with_url_parse_mode_floor(url_mode, sub () {
                uploadStream(target, is, opts);
            });
        });
    }

    #! Gets supported read options
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return LocationOpts + {
            "encoding_errors": EncodingErrorsOption,
        };
    }

    #! Gets supported write options
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return LocationOpts;
    }

    #! Uploads data from an InputStream using simple upload when small or a Graph upload session when larger
    private uploadStream(hash<auto> target, Qore::InputStream is, *hash<auto> opts, *int known_total) {
        string encoded_path = OneDriveDataProviderBase::getItemPathSegments(target.path, True);
        string content_type = opts.content_type.val() && opts.content_type != "auto"
            ? opts.content_type
            : (get_mime_type_from_ext(target.path) ?? MimeTypeOctetStream);

        int chunk_size = upload_chunk_size;
        binary first = readExact(is, chunk_size);
        *binary peek_next = first.size() == chunk_size ? is.read(1) : NOTHING;

        # Simple single-request upload when entire file fits in one chunk and <= 4 MiB
        if (!exists peek_next && first.size() <= SimpleUploadThreshold) {
            string path = target.drive_base + "/root:" + encoded_path + "/content";
            rest.restDoRawRequestWithOptions("PUT", path, first, {"Content-Type": content_type});
            return;
        }

        # Microsoft Graph upload sessions require the exact total size in Content-Range on every chunk.
        # If total size is unknown (streaming OutputStreamWrapper), spool to a temp file so RAM stays O(chunk_size).
        *string spool_path;
        Qore::InputStream src_stream;
        int total_size;
        on_exit {
            if (exists spool_path) {
                try {
                    unlink(spool_path);
                } catch () {
                }
            }
        }
        if (exists known_total && known_total >= 0) {
            total_size = known_total;
            # Use first + peek_next directly via a small sequential reader below
            src_stream = is;
        } else {
            hash<FsUtil::TmpFileHash> tmp = FsUtil::make_tmp_file("qore-onedrive-upload-");
            spool_path = tmp.path;
            tmp.file.write(first);
            total_size = first.size();
            if (exists peek_next) {
                tmp.file.write(peek_next);
                total_size += peek_next.size();
            }
            while (*binary b = is.read(64 * 1024)) {
                tmp.file.write(b);
                total_size += b.size();
            }
            tmp.file.close();
            first = binary();
            remove peek_next;
            src_stream = new FileInputStream(spool_path);
        }

        # 1. Create upload session (authenticated with Bearer token on Graph host)
        string session_path = target.drive_base + "/root:" + encoded_path + "/createUploadSession";
        hash<auto> session_body = {
            "item": {
                "@microsoft.graph.conflictBehavior": opts.conflict_behavior ?? "replace",
            },
        };
        hash<auto> sess_resp = rest.restPost(session_path, session_body);
        *string upload_url = sess_resp.body.uploadUrl;
        if (!upload_url.val()) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("createUploadSession for %y returned no uploadUrl", target.path);
        }

        # 2. Create an UNAUTHENTICATED client for the pre-authenticated uploadUrl (NO Authorization header!)
        hash<auto> parsed = parse_url(upload_url);
        if (!parsed.protocol.val() || !parsed.host.val()) {
            throw "ONEDRIVE-UPLOAD-ERROR", sprintf("invalid uploadUrl %y returned by createUploadSession",
                mask_diagnostic_url(upload_url));
        }
        string origin = sprintf("%s://%s%s", parsed.protocol, parsed.host,
            parsed.port ? sprintf(":%d", parsed.port) : "");
        string upload_path = parsed.path ?? "/";
        hash<auto> up_opts = {
            "url": origin,
            "data": "bin",
            "timeout": rest.getTimeout(),
            "connect_timeout": rest.getConnectTimeout(),
        } + (rest.getCredentialTlsOptions() ?? {});
        RestClientIo::RestClientIo upload_client(up_opts);

        # 3. Stream 320 KiB-aligned chunks to uploadUrl without Authorization header
        try {
            int offset = 0;
            while (offset < total_size) {
                int want = min(chunk_size, total_size - offset);
                binary chunk = binary();
                if (first.size()) {
                    chunk += remove first;
                }
                if (exists peek_next && chunk.size() < want) {
                    chunk += remove peek_next;
                }
                if (chunk.size() < want) {
                    chunk += readExact(src_stream, want - chunk.size());
                }
                if (!chunk.size()) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("unexpected EOF while uploading %y at offset %d/%d",
                        target.path, offset, total_size);
                }
                int end = offset + chunk.size();
                string range = sprintf("bytes %d-%d/%d", offset, end - 1, total_size);
                hash<auto> put_resp = upload_client.restDoRawRequestWithOptions("PUT", upload_path, chunk, {
                    "Content-Type": MimeTypeOctetStream,
                    "Content-Range": range,
                }, {"redirect_passthru": True});
                if (end < total_size && put_resp.status_code != 202) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("upload session chunk %s for %y returned HTTP %d "
                        "(expected 202)", range, target.path, put_resp.status_code);
                }
                if (end == total_size && (put_resp.status_code < 200 || put_resp.status_code >= 300)) {
                    throw "ONEDRIVE-UPLOAD-ERROR", sprintf("final upload session chunk %s for %y returned HTTP %d",
                        range, target.path, put_resp.status_code);
                }
                offset = end;
            }
        } catch (hash<ExceptionInfo> ex) {
            # Best-effort cancel of incomplete upload session (unauthenticated)
            try {
                upload_client.restDoRawRequestWithOptions("DELETE", upload_path, NOTHING, NOTHING,
                    {"error_passthru": True});
            } catch () {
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
