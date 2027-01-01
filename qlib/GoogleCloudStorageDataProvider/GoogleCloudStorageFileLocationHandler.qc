# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GoogleCloudStorageFileLocationHandler class definition

/* GoogleCloudStorageFileLocationHandler.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the GoogleCloudStorageDataProvider module
public namespace GoogleCloudStorageDataProvider {
#! Native file location handler for Google Cloud Storage connections
/** Returned by \c GoogleCloudStorageRestClient::GoogleCloudStorageRestConnection::getFileLocationHandler(),
    so that a \c "conn://" location naming a Google Cloud Storage connection transfers objects directly as
    streams rather than buffering the whole object in memory.

    - **Reading** streams the response body from \c ?alt=media incrementally via
      @ref RestClientIo::RestClientIo::restDoRawRequestInputStream() "restDoRawRequestInputStream()".  Response
      headers and status are checked before returning.
    - **Writing** uses a single \c uploadType=media request for small objects and a GCS resumable upload
      (chunks aligned to 256 KiB multiples, \c Content-Range with \c 308 Resume Incomplete) for larger or
      streamed objects.  Cross-host resumable session redirects are refused so the GCP bearer token is never
      sent to another host.
*/
public class GoogleCloudStorageFileLocationHandler inherits FileLocationHandler::AbstractFileLocationHandler {
    public {
        #! Location options accepted by this handler
        const LocationOpts = {
            "container": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the GCS bucket name; when omitted, the first path segment of the location is used as "
                    "the bucket and the remainder as the object name",
            },
            "generation": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "a specific object generation to read",
            },
            "content_type": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the MIME content type for writes; derived from the object name when omitted",
            },
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "character encoding for text reads and writes",
            },
        };
    }

    private {
        #! Internal transfer provider reusing GCS auth, retry, and error handling
        GoogleCloudStorageFileTransferProvider prov;
    }

    #! Creates the handler from a GCS REST client and auth context
    constructor(GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo rest, hash<GcsAuthContext> auth) {
        prov = new GoogleCloudStorageFileTransferProvider(rest, auth);
    }

    #! Creates the handler from provider constructor options (used by GoogleCloudStorageRestConnection)
    constructor(*hash<auto> options) {
        prov = new GoogleCloudStorageFileTransferProvider(options);
    }

    #! Returns the transfer provider (for testing or advanced use)
    GoogleCloudStorageFileTransferProvider getTransferProvider() {
        return prov;
    }

    #! Retrieves a text file from the given location
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        string str = prov.get(t.bucket, t.object, opts.generation).toString(opts.encoding ?? "UTF-8");
        return AbstractFileLocationHandler::checkTextEncoding(AbstractFileLocationHandler::forceEncoding(str,
            opts.encoding), opts.encoding_errors, sprintf("Google Cloud Storage file location %y", location));
    }

    #! Retrieves a binary file from the given location
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        return prov.get(t.bucket, t.object, opts.generation);
    }

    #! Returns a poll operation that downloads the object's content
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        return prov.startPollGet(t.bucket, t.object, opts.generation);
    }

    #! Returns a stream reader for the object's data at the given location
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        return new StreamReader(getBinaryStreamImpl(scheme, location, opts), opts.encoding, opts.encoding_errors);
    }

    #! Returns an input stream that reads the object's data incrementally as it is received
    /** The response headers and status are checked before the stream is returned, so an error response is raised
        here rather than on the first read.  The body is read from Google Cloud Storage as the stream is read.

        @note
        - a network or transfer error occurring after the headers are received is raised while reading the stream
        - an open stream holds a connection or stream slot in the client's connection pool until it is read to
          EOF or destroyed (which cancels the transfer)
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        return prov.getStream(t.bucket, t.object, opts.generation);
    }

    #! Writes data to an object at the given location
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        if (opts.encoding && contents.typeCode() == NT_STRING && opts.encoding != contents.encoding()) {
            contents = convert_encoding(contents, opts.encoding);
        }
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        string content_type = GoogleCloudStorageFileLocationHandler::getContentType(t.object, opts);
        prov.put(t.bucket, t.object, binary(contents), content_type);
    }

    #! Returns an output stream that uploads what is written to it through a GCS resumable upload
    /** Small uploads that fit in a single chunk are sent via \c uploadType=media; larger uploads stream in
        256 KiB-aligned resumable upload chunks.

        @note for code that gets no environment variables of the host itself, with a credential whose location has a
        reference to an environment variable, the whole upload is made with the token that is valid when the stream is
        created; the upload fails if the stream is still open when the token expires, which can be five minutes later
    */
    private FileLocationHandler::OutputStreamWrapper getOutputStreamImpl(string scheme, string location,
            *hash<auto> opts) {
        hash<auto> t = GoogleCloudStorageFileLocationHandler::split(location, opts);
        string content_type = GoogleCloudStorageFileLocationHandler::getContentType(t.object, opts);
        UrlParseMode url_mode = get_url_parse_mode();
        *hash<auto> auth_hdr = prov.getUploadHeaders();
        return FileLocationHandler::OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            call_with_url_parse_mode_floor(url_mode, sub () {
                prov.putStream(t.bucket, t.object, is, content_type, auth_hdr);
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

    #! Returns the MIME content type for a write
    static string getContentType(string object, *hash<auto> opts) {
        if (opts.content_type.val() && opts.content_type != "auto") {
            return opts.content_type;
        }
        return get_mime_type_from_ext(object) ?? MimeTypeOctetStream;
    }

    #! Splits a location into a GCS bucket and object name
    static hash<auto> split(string location, *hash<auto> opts) {
        string loc = location;
        if (loc.val() && loc[0] == "/") {
            splice loc, 0, 1;
        }
        if (opts.container.val()) {
            if (!loc.val()) {
                throw "LOCATION-ERROR", sprintf("Google Cloud Storage location %y has no object name", location);
            }
            return {"bucket": opts.container, "object": loc};
        }
        int slash = loc.find("/");
        if (slash <= 0 || slash == loc.length() - 1) {
            throw "LOCATION-ERROR", sprintf("Google Cloud Storage location %y must be '<bucket>/<object>' or "
                "specify the 'container' option", location);
        }
        return {
            "bucket": loc.substr(0, slash),
            "object": loc.substr(slash + 1),
        };
    }
}

#! Internal transfer provider exposing GCS streaming read and resumable write operations
public class GoogleCloudStorageFileTransferProvider inherits GoogleCloudStorageDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "file-transfer",
            "type": "GoogleCloudStorageFileTransferProvider",
            "constructor_options": ConstructorOptions,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Maximum consecutive 308 responses making no progress before aborting a resumable upload
        /** @see https://cloud.google.com/storage/docs/performing-resumable-uploads
        */
        const MaxNoProgressRetries = 3;
    }

    private {
        int resumable_chunk_size = ResumableChunkSize;
    }

    constructor(GoogleCloudStorageRestClient::GoogleCloudStorageRestClientIo rest, hash<GcsAuthContext> auth)
            : GoogleCloudStorageDataProviderBase(rest, auth) {
    }

    constructor(*hash<auto> options) : GoogleCloudStorageDataProviderBase(options) {
    }

    string getName() { return ProviderInfo.name; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    #! Sets the resumable upload chunk size (must be a positive multiple of 256 KiB)
    setResumableChunkSize(int size) {
        if (size <= 0 || (size % ResumableChunkMultiple) != 0) {
            throw "GCS-UPLOAD-ERROR", sprintf("resumable chunk size %d must be a positive multiple of %d bytes",
                size, ResumableChunkMultiple);
        }
        resumable_chunk_size = size;
    }

    #! Downloads an object's content into memory
    binary get(string bucket, string object, *int generation) {
        hash<auto> resp = doGcsRequest("GET", GoogleCloudStorageObjectUtil::objectPath(bucket, object), {
            "alt": "media",
            "generation": generation,
        }, NOTHING, {
            "Accept-Encoding": "identity",
        }, True);
        return GoogleCloudStorageDownloadObjectDataProvider::getRawBody(resp);
    }

    #! Returns a poll operation that downloads an object's content
    Qore::AbstractPollOperation startPollGet(string bucket, string object, *int generation) {
        string path = GoogleCloudStorageDataProviderBase::addQuery(
            GoogleCloudStorageObjectUtil::objectPath(bucket, object), {
                "alt": "media",
                "generation": generation,
            });
        return new GoogleCloudStoragePollOperation(getOwnRestClient(), path,
            getGcsHeaders({"Accept-Encoding": "identity"}));
    }

    #! Returns an input stream that reads an object's content incrementally
    Qore::InputStream getStream(string bucket, string object, *int generation) {
        return doGcsRequestStream("GET", GoogleCloudStorageObjectUtil::objectPath(bucket, object), {
            "alt": "media",
            "generation": generation,
        }, NOTHING, {
            "Accept-Encoding": "identity",
        }).stream;
    }

    #! Uploads content from memory
    put(string bucket, string object, binary content, string content_type) {
        putStream(bucket, object, new BinaryInputStream(content), content_type);
    }

    #! Returns the authorization headers for putStream() in another thread, or nothing if it needs none
    /** Only library code that calls this method directly gets the headers (see getCallAuthHeaders())
    */
    *hash<auto> getUploadHeaders() {
        return getCallAuthHeaders();
    }

    #! Uploads content from a stream, using a single request when small or a GCS resumable upload when larger
    /** @param bucket the bucket
        @param object the name of the object
        @param is the stream with the content
        @param content_type the content type of the object
        @param auth_hdr the headers of getUploadHeaders() if the upload runs in another thread than the call
    */
    putStream(string bucket, string object, Qore::InputStream is, string content_type, *hash<auto> auth_hdr) {
        int chunk_size = resumable_chunk_size;
        binary first = readExact(is, chunk_size);
        *binary peek_next = first.size() == chunk_size ? is.read(1) : NOTHING;

        # Single-request upload when entire stream fits in one chunk and <= ResumableUploadThreshold
        if (!exists peek_next && first.size() <= ResumableUploadThreshold) {
            string path = sprintf("%s/b/%s/o", GoogleCloudStorageRestClient::GcsUploadPrefix,
                encode_url(bucket, True));
            doGcsRawRequest("POST", path, {
                "uploadType": "media",
                "name": object,
            }, first, content_type, auth_hdr);
            return;
        }

        # the headers of the last request are also those of the one that ends a failed upload, made in a closure
        *hash<auto> call_hdr = auth_hdr ?? getCallAuthHeaders();

        # Initiate GCS resumable upload session (total size unknown until EOF)
        string init_path = sprintf("%s/b/%s/o", GoogleCloudStorageRestClient::GcsUploadPrefix,
            encode_url(bucket, True));
        hash<auto> init_resp = doGcsRequest("POST", init_path, {"uploadType": "resumable"}, {
            "name": object,
            "contentType": content_type,
        }, {
            "X-Upload-Content-Type": content_type,
        } + call_hdr);
        *string location = init_resp.headers.location ?? init_resp.headers.Location;
        if (!location.val()) {
            throw "GCS-UPLOAD-ERROR", sprintf("resumable upload session for object %y in bucket %y returned HTTP %d "
                "with no Location header", object, bucket, init_resp.status_code);
        }
        string session = validateSessionPath(location, object, bucket);

        try {
            binary cur = first;
            *binary carried = peek_next;
            int offset = 0;
            int no_progress = 0;

            while (True) {
                # Determine if this is the final chunk
                if (!exists carried && cur.size() == chunk_size) {
                    carried = is.read(1);
                }
                bool is_final = !exists carried;
                int len = cur.size();
                int end = offset + len;
                string range;
                if (is_final) {
                    range = end > 0 ? sprintf("bytes %d-%d/%d", offset, end - 1, end) : "bytes */0";
                } else {
                    range = sprintf("bytes %d-%d/*", offset, end - 1);
                }

                if (!auth_hdr) {
                    call_hdr = getCallAuthHeaders();
                }
                hash<auto> resp = putChunk(session, cur, content_type, range, call_hdr);
                if (is_final && resp.status_code >= 200 && resp.status_code < 300) {
                    return;
                }
                if (resp.status_code != ResumeIncompleteStatusCode) {
                    throw "GCS-UPLOAD-ERROR", sprintf("%s chunk of resumable upload of %y in %y returned HTTP %d "
                        "instead of %s", is_final ? "final" : "intermediate", object, bucket, resp.status_code,
                        is_final ? "200/201/308" : string(ResumeIncompleteStatusCode));
                }

                # Check server-acknowledged Range (handles partial chunk acceptance on both intermediate and final
                # chunks;
                # https://cloud.google.com/storage/docs/performing-resumable-uploads)
                int ack = getAcknowledgedEnd(resp, offset, end, object, bucket);
                if (is_final && ack == end) {
                    throw "GCS-UPLOAD-ERROR", sprintf("final chunk of resumable upload of %y in %y returned HTTP %d "
                        "after acknowledging all %d bytes", object, bucket, resp.status_code, end);
                }
                if (ack == offset) {
                    if (++no_progress >= MaxNoProgressRetries) {
                        throw "GCS-UPLOAD-ERROR", sprintf("resumable upload of %y in %y made no progress after %d "
                            "consecutive 308 responses at offset %d", object, bucket, no_progress, offset);
                    }
                } else {
                    no_progress = 0;
                }

                binary leftover = ack < end ? cur.substr(ack - offset) : binary();
                offset = ack;

                # Assemble next chunk: leftover + carried + read from stream up to chunk_size
                binary next_buf = leftover;
                if (exists carried) {
                    next_buf += remove carried;
                }
                if (!is_final) {
                    if (next_buf.size() < chunk_size) {
                        next_buf += readExact(is, chunk_size - next_buf.size());
                    } else if (next_buf.size() > chunk_size) {
                        carried = next_buf.substr(chunk_size);
                        next_buf = next_buf.substr(0, chunk_size);
                    }
                }
                cur = next_buf;
            }
        } catch (hash<ExceptionInfo> ex) {
            # Best-effort single-attempt cancel of incomplete resumable session so no orphaned session remains
            # (no retry pauses; deferred cancellation so cleanup completes)
            defer_thread_cancel(sub () {
                try {
                    DataProvider::DataProviderRetryUtil::runWithoutRetries(sub () {
                        doGcsRawRequest("DELETE", session, NOTHING, binary(), content_type, call_hdr,
                            {"error_passthru": True});
                    });
                } catch () {
                }
            });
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

    private string validateSessionPath(string location, string object, string bucket) {
        hash<auto> url = parse_url(location);
        if (!url.path.val()) {
            throw "GCS-UPLOAD-ERROR", sprintf("resumable upload session URI %y for %y in %y has no path",
                mask_diagnostic_url(location), object, bucket);
        }
        if (url.host.val()) {
            hash<auto> own = parse_url(getOwnRestClient().getUrl());
            string url_proto = (url.protocol ?? own.protocol ?? "https").lwr();
            string own_proto = (own.protocol ?? "https").lwr();
            int url_port = url.port ?? (url_proto == "http" ? 80 : 443);
            int own_port = own.port ?? (own_proto == "http" ? 80 : 443);
            if (url_proto != own_proto || url.host.lwr() != (own.host ?? "").lwr() || url_port != own_port) {
                throw "GCS-UPLOAD-ERROR", sprintf("resumable upload session for %y in %y is hosted at "
                    "%s://%s:%d, which differs from connection origin %s://%s:%d (refusing to send credentials "
                    "to another origin)", object, bucket, get_masked_url_scheme(url_proto), url.host, url_port,
                    get_masked_url_scheme(own_proto), own.host, own_port);
            }
        }
        return url.path;
    }

    private hash<auto> putChunk(string session, binary chunk, string content_type, string range,
            *hash<auto> auth_hdr) {
        hash<auto> resp;
        try {
            resp = doGcsRawRequest("PUT", session, NOTHING, chunk, content_type, {
                "Content-Range": range,
            } + auth_hdr, {"redirect_passthru": True});
        } catch (hash<ExceptionInfo> ex) {
            int status = ex.arg.typeCode() == NT_HASH ? ex.arg.status_code ?? 0 : 0;
            if (ex.err != "REST-RESPONSE-ERROR" || (status != ResumeIncompleteStatusCode
                    && !(status >= 300 && status < 400 && exists ex.arg.headers.location))) {
                rethrow;
            }
            resp = ex.arg;
        }
        if (resp.status_code >= 300 && resp.status_code < 400 && exists resp.headers.location) {
            throw "REST-RESPONSE-ERROR", sprintf("HTTP %d redirect refused. The app may have acted.",
                resp.status_code), {"status_code": resp.status_code};
        }
        return resp;
    }

    private int getAcknowledgedEnd(hash<auto> resp, int offset, int end, string object, string bucket) {
        *string range = resp.headers.range ?? resp.headers.Range;
        if (!range.val()) {
            # Per GCS resumable upload spec, a 308 without a Range header means the server has received 0 bytes;
            # if bytes were already acknowledged (offset > 0), that is an inconsistent state / error
            if (offset > 0) {
                throw "GCS-UPLOAD-ERROR", sprintf("resumable upload of %y in %y received 308 with no Range header "
                    "after %d bytes were already acknowledged", object, bucket, offset);
            }
            return 0;
        }
        *string last_byte = (range =~ x/^(?:bytes=)?0-(\d{1,18})$/)[0];
        if (!exists last_byte) {
            throw "GCS-UPLOAD-ERROR", sprintf("resumable upload of %y in %y received invalid Range header %y",
                object, bucket, range);
        }
        int ack = last_byte.toInt() + 1;
        if (ack < offset || ack > end) {
            throw "GCS-UPLOAD-ERROR", sprintf("resumable upload of %y in %y acknowledged %d bytes (expected %d..%d)",
                object, bucket, ack, offset, end);
        }
        return ack;
    }
}

#! Poll operation that downloads a GCS object and returns its raw binary body
public class GoogleCloudStoragePollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        Qore::AbstractPollOperation op;
        string path;
    }

    constructor(RestClientIo::RestClientIo rest, string path, *hash<auto> headers) {
        self.path = path;
        op = rest.startPollRawRequest("GET", path, NOTHING, headers);
    }

    string getGoal() {
        return sprintf("GCS GET %s", path);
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
        return GoogleCloudStorageDownloadObjectDataProvider::getRawBody(op.getOutput());
    }

    abort() {
        op.abort();
    }
}
}
