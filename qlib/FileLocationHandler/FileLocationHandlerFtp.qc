# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerFtp.qc module for returning file data from a URL-like location string

/*  FileLocationHandlerFtp Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
#! Collects the data and uploads them when the stream is closed; a stream that is cancelled or dropped uploads nothing
class FileLocationHandlerFtpOutputStreamWrapper inherits OutputStreamWrapper {
    private {
        FtpClient client;
        #! the directory of the file
        string dir;
        string file;
    }

    constructor(FtpClient client, string dir, string file)
            : OutputStreamWrapper(new BinaryOutputStream(), new WaitGroup()) {
        self.client = client;
        self.dir = dir;
        self.file = file;
    }

    #! Uploads the data; has no effect if they were already uploaded
    close() {
        if (!isCompleted()) {
            OutputStreamWrapper::close();
        }
    }

    #! Uploads the data
    /** If this fails, @ref close() can be called again, also that of a copy: it uploads all data then
    */
    private completeImpl() {
        BinaryOutputStream bos = cast<BinaryOutputStream>(getStream());
        # another thread can delete this object during the upload, but a copy can still use the client
        FtpClient ftp = client;
        # this empties the stream
        binary data = bos.getData();
        bool ok = False;
        on_exit if (!ok) {
            # nothing can be written meanwhile, so the data stay in their order
            bos.write(data);
            ftp.disconnect();
        }
        if (!ftp.isConnected()) {
            # an upload has failed before: put() would connect as well, but not change to the directory of the file
            ftp.connect();
            if (dir) {
                ftp.cwd(path: dir);
            }
        }
        ftp.put(input_stream: new BinaryInputStream(source: data), remote_path: file);
        ok = True;
        bos.close();
    }
}

#! Non-blocking retrieval of a single file over FTP
/** Adapts the composite @ref FtpClientIo::FtpClientPollOperation "FtpClientPollOperation" -- which is driven
    a phase at a time -- to the single @ref Qore::AbstractPollOperation "AbstractPollOperation" contract the
    file location handlers expose, and follows the same path as the blocking implementation: log in, change
    to the file's directory, then retrieve it by name.
*/
class FileLocationHandlerFtpPollOperation inherits Qore::AbstractPollOperation<auto> {
    public {
        #! The default FTP control port
        const DefaultFtpPort = 21;

        #! Logging in to the server
        const SPS_LOGIN = "login";
        #! Changing to the file's directory
        const SPS_CWD = "cwd";
        #! Retrieving the file
        const SPS_GET = "get";
        #! The file has been retrieved
        const SPS_COMPLETE = "complete";
    }

    private {
        FtpClientIo::FtpClientPollOperation op;
        string remote_dir;
        string remote_file;
        string url;
        string state = SPS_LOGIN;
        *binary output;
    }

    #! Creates the operation; performs no I/O
    /** @param scheme the scheme being used ("ftp" or "ftps")
        @param location the location string without the scheme
        @param ssl_verify_cert the TLS verification setting; @ref nothing: the process-wide TLS verification mode
        applies
        @param ssl_trust_store the CA certificates that the server is verified against, if not those of the process
        @param max_response_body_size the maximum size in bytes of the file; 0 or @ref nothing "nothing": no limit

        @throw LOCATION-ERROR the location does not name a file
        @throw FTP-OPTION-ERROR \a max_response_body_size is negative
    */
    constructor(string scheme, string location, *bool ssl_verify_cert, *SSLTrustStore ssl_trust_store,
            *int max_response_body_size) {
        url = scheme + "://" + location;
        hash<UrlInfo> url_info = parse_url(url);
        if (url_info.path.val()) {
            remote_file = basename(url_info.path);
            remote_dir = dirname(url_info.path);
        }
        if (!remote_file.val()) {
            throw "LOCATION-ERROR", sprintf("FTP location %y missing file path", mask_diagnostic_url(url));
        }
        bool secure = scheme == "ftps";
        # NOTE: positional arguments are required here; the named form fails with
        # NAMED-CALL-NOT-SUPPORTED, as the signature is not resolved at parse time
        # without ssl_verify_cert, the process-wide TLS verification mode applies (qore#8721)
        op = new FtpClientIo::FtpClientPollOperation(url_info.host, url_info.port ?? DefaultFtpPort, secure,
            secure, decode_url_userinfo(url_info.username, False, "FTP-URL-ERROR"),
            decode_url_userinfo(url_info.password, True, "FTP-URL-ERROR"), NOTHING, ssl_verify_cert,
            ssl_trust_store, max_response_body_size);
    }

    #! Returns the goal of the operation
    string getGoal() {
        return sprintf("FTP retrieve %y", mask_diagnostic_url(url));
    }

    #! Returns the current state
    string getState() {
        return state;
    }

    #! Returns @ref True when the file has been retrieved
    bool goalReached() {
        return state == SPS_COMPLETE;
    }

    #! Continues the poll operation
    /** @return a @ref Qore::SocketPollInfo "SocketPollInfo" hash if more I/O is needed, or nothing when the
        transfer is complete

        @throw FTP-POLL-ERROR the operation is not ready and has nothing to wait for

        @throw LOCATION-ERROR the server refused the change of directory
    */
    *hash<SocketPollInfo> continuePoll() {
        while (True) {
            AbstractPollOperation cur = op.getCurrentPollOp();
            *hash<SocketPollInfo> rv = cur.continuePoll();
            # NOTE: readiness is checked before \a rv is returned, and not after; the poll cycle that
            # finishes establishing the data connection also starts the transfer, so it returns a
            # descriptor to wait on that nothing will ever arrive on until the transfer command is sent
            if (!op.currentOpReady()) {
                if (!rv) {
                    throw "FTP-POLL-ERROR", sprintf("FTP operation for %y cannot continue in state %y and "
                        "has nothing to wait for", mask_diagnostic_url(url), cur.getState());
                }
                return rv;
            }
            if (!op.advancePhase()) {
                continue;
            }
            switch (state) {
                case SPS_LOGIN:
                    if (remote_dir.val()) {
                        state = SPS_CWD;
                        op.submitCommand("CWD", remote_dir);
                        continue;
                    }
                    state = SPS_GET;
                    op.submitGet(remote_file);
                    continue;

                case SPS_CWD: {
                    *hash<FtpClientIo::FtpCommandResult> resp = op.getCommandResult();
                    if ((resp.code / 100) != 2) {
                        throw "LOCATION-ERROR", sprintf("cannot change to directory %y for FTP location "
                            "%y: %s", remote_dir, mask_diagnostic_url(url), resp.message);
                    }
                    state = SPS_GET;
                    op.submitGet(remote_file);
                    continue;
                }
            }
            output = op.getTransferResult().data;
            state = SPS_COMPLETE;
            return;
        }
    }

    #! Returns the file's data
    auto getOutput() {
        return output ?? binary();
    }

    #! Aborts the operation
    abort() {
        op.getCurrentPollOp().abort();
    }
}

#! The class for handling "ftp(s)://"" locations
class FileLocationHandlerFtp inherits AbstractFileLocationHandler {
    public {
        #! Valid common file location options
        /**
        */
        const FtpClientLocationOpts = {
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the encoding of the file's data (read / write)",
            },
            "ssl_ca_cert_data": <FileHandlerOptionInfo>{
                "type": "data",
                "desc": "CA certificates in PEM format (string), or one in DER format (binary); if set, the server's "
                    "certificate is verified against these CA certificates instead of the default CA certificates of "
                    "the system (ftps:// locations; since FileLocationHandler 3.20)",
            },
            "ssl_ca_file": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the location of a file with CA certificates in PEM format; if set, the server's certificate "
                    "is verified against these CA certificates instead of the default CA certificates of the system; "
                    "with `ssl_ca_cert_data`, against the certificates of both (ftps:// locations; since "
                    "FileLocationHandler 3.20)",
            },
            "ssl_verify_cert": <FileHandlerOptionInfo>{
                "type": "bool",
                "desc": "the server's certificate will only be accepted if it's verified; if not set, the "
                    "process-wide TLS verification mode applies (ftps:// locations; since FileLocationHandler 3.0)",
            },
        };

        #! Valid FTP location read options
        /** @since FileLocationHandler 3.0
        */
        const FtpClientLocationReadOpts = FtpClientLocationOpts + {
            "encoding_errors": EncodingErrorsOption,
            "max_response_body_size": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "the maximum size in bytes of a file that is received into memory, 0 (the default) for no "
                    "limit; a larger file fails the read; a file that is read as a stream is not limited",
            },
        };
    }

    #! The network for the code that calls it (qore#6959), and the domains of the location of the CA certificates
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        return DOM_NETWORK | AbstractFileLocationHandler::getOptionCallerDomains(opts);
    }

    #! Returns the trust store of the CA certificate options, if any (qore#10227)
    /** The options are processed by the \c HttpClientIo module, as those of connections are, so that they give the same
        results and errors; the module is loaded only if an option is set, as this module declares no dependency on it

        @throw LOCATION-ERROR an option has a value of the wrong type or holds no valid CA certificates
    */
    private static *SSLTrustStore getCaTrustStore(*hash<auto> opts) {
        if (!opts.ssl_ca_cert_data.val() && !opts.ssl_ca_file.val()) {
            return;
        }
        load_module("HttpClientIo");
        return call_function("HttpClientIo::http_client_ca_trust_store",
            opts{"ssl_ca_cert_data", "ssl_ca_file"}, "LOCATION-ERROR");
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the string of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an FTP transfer
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        FtpClient f = getFtpClient(scheme, location, opts, \file);
        return AbstractFileLocationHandler::checkTextEncoding(f.getAsString(file, opts.encoding),
            opts.encoding_errors, AbstractFileLocationHandler::getRequestedLocation(scheme, location));
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an FTP transfer
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        FtpClient f = getFtpClient(scheme, location, opts, \file);
        return f.getAsBinary(remote_path: file);
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data

        @throw LOCATION-ERROR the location does not name a file

        @note No I/O is performed until the returned operation is driven
    */
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        # the values are read only as a boolean value and an integer, as for a location string (qore#8909)
        # the CA certificates turn the verification on unless ssl_verify_cert is False (qore#10227)
        *SSLTrustStore store = FileLocationHandlerFtp::getCaTrustStore(opts);
        return new FileLocationHandlerFtpPollOperation(scheme, location, exists opts.ssl_verify_cert
            ? location_bool_option(scheme + "://" + location, "ssl_verify_cert", opts.ssl_verify_cert)
            : (store ? True : NOTHING), store, exists opts.max_response_body_size
                ? location_int_option(scheme + "://" + location, "max_response_body_size", opts.max_response_body_size)
                : NOTHING);
    }

    #! Returns a stream reader for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an FTP transfer
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        return new StreamReader(getBinaryStreamImpl(scheme, location, opts), opts.encoding, opts.encoding_errors);
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, which are delivered as they are received

        @note
        - The file is transferred in a background thread; an error in the transfer is raised by the returned
          stream, so an incomplete file is never taken for a complete one
        - This method can throw any exception related to connecting to the FTP server
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        FtpClient f = getFtpClient(scheme, location, opts, \file);

        StreamPipe pipe(sync_close: False);
        # the thread refers to the output stream only: with the pipe, it would keep the input stream too, and the
        # transfer would not end when the reader drops the stream before its end (qore#10323)
        PipeOutputStream os = pipe.getOutputStream();
        # the file is transferred in the background and written to the pipe as it is received
        background sub () {
            try {
                f.get(file, os);
                os.close();
            } catch (hash<ExceptionInfo> ex) {
                # the reader gets the error instead of the end of the data
                os.reportError(ex);
            }
            try {
                f.disconnect();
            } catch (hash<ExceptionInfo> ex) {
                # the connection is closed in any case
            }
        }();

        return pipe.getInputStream();
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @note This method can throw any exception related to making an FTP transfer
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        # convert encoding if necessary
        if (opts.encoding && contents.typeCode() == NT_STRING && opts.encoding != contents.encoding()) {
            contents = convert_encoding(contents, opts.encoding);
        }
        string file;
        FtpClient f = getFtpClient(scheme, location, opts, \file);
        return f.put(contents.typeCode() == NT_STRING
            ? new StringInputStream(contents)
            : new BinaryInputStream(contents), file);
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object is uploaded when OutputStreamWrapper::close() is called; if
          the upload fails, another call uploads all data again;
          OutputStreamWrapper::waitForIo() is retained for API compatibility
        - This method can throw any exception related to making an FTP transfer
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        FtpClient f = getFtpClient(scheme, location, opts, \file);
        string dir = dirname(parse_url(scheme + "://" + location).path);
        return new FileLocationHandlerFtpOutputStreamWrapper(f, dir, file);
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return FtpClientLocationReadOpts;
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return FtpClientLocationOpts;
    }

    #! Returns an FTP client for the given location
    /*
        @note This method can throw any exception related to making an FTP connection
    */
    private FtpClient getFtpClient(string scheme, string location, *hash<auto> opts, reference<string> file) {
        location = scheme + "://" + location;

        hash<UrlInfo> url_info = parse_url(location);
        if (url_info.path) {
            file = basename(url_info.path);
        }
        if (!file) {
            throw "LOCATION-ERROR", sprintf("FTP location %y missing file path", mask_diagnostic_url(location));
        }
        FtpClient f(url: location);
        # without ssl_verify_cert, the process-wide TLS verification mode applies (qore#8721); the value is read only
        # as a boolean value, as for a location string: by truthiness, an empty list, 0.0 or "0" turned
        # verification off (qore#8909)
        if (exists opts.ssl_verify_cert) {
            f.setSslVerifyCert(location_bool_option(location, "ssl_verify_cert", opts.ssl_verify_cert));
        }
        # the CA certificates turn the verification on unless ssl_verify_cert is False (qore#10227)
        if (*SSLTrustStore store = FileLocationHandlerFtp::getCaTrustStore(opts)) {
            f.setSslTrustStore(store);
            if (!exists opts.ssl_verify_cert) {
                f.setSslVerifyCert(True);
            }
        }
        if (exists opts.max_response_body_size) {
            f.setMaxResponseBodySize(location_int_option(location, "max_response_body_size",
                opts.max_response_body_size));
        }
        f.connect();
        string dir = dirname(url_info.path);
        if (dir) {
            f.cwd(path: dir);
        }
        return f;
    }
}
}
