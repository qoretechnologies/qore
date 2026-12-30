# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerSftp.qc module for returning file data from a URL-like location string

/*  FileLocationHandlerSftp Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
#! The data of an SFTP upload; records if the client has started to read them
/** The client opens the remote file, which creates or truncates it, before it reads any data
*/
class FileLocationHandlerSftpInputStream inherits Qore::InputStream {
    private:internal {
        #! The data
        Qore::InputStream is;

        #! Whether data were requested
        bool was_read = False;
    }

    constructor(Qore::InputStream is) {
        self.is = is;
    }

    #! Returns @ref True if data were requested
    bool wasRead() {
        return was_read;
    }

    *binary read(int limit) {
        was_read = True;
        return is.read(limit);
    }

    int peek() {
        was_read = True;
        return is.peek();
    }
}

#! The class for handling "sftp://"" locations
/** Does not currently support non-blocking I/O operations
*/
class FileLocationHandlerSftp inherits AbstractFileLocationHandler {
    public {
        #! Valid SFTP location options
        /** supported options:
            - \c encoding: the output string encoding for text files
            - \c encoding_errors: (read) what text that is not valid in its encoding gives; see
              @ref filelocationhandler_encoding_errors
            - \c max_response_body_size: (read) the maximum size in bytes of a file that is received into memory
            - \c ssh2_private_key: the path to the private key file
            - \c ssh2_public_key: the path to the public key file
        */
        const SftpClientLocationOpts = {
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "file encoding (read / write)",
            },
            "ssh2_private_key": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the private key file",
            },
            "ssh2_public_key": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the public key file",
            },
        };

        #! Valid SFTP location read options
        /** @since FileLocationHandler 3.0
        */
        const SftpClientLocationReadOpts = SftpClientLocationOpts + {
            "encoding_errors": EncodingErrorsOption,
            "max_response_body_size": <FileHandlerOptionInfo>{
                "type": "int",
                "desc": "the maximum size in bytes of a file that is received into memory, 0 (the default) for no "
                    "limit; a larger file fails the read; a file that is read as a stream is not limited",
            },
        };
    }

    #! The network for the code that calls it (qore#6959)
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        # the key files are local files that the handler reads for the caller (qore#6959)
        return DOM_NETWORK | AbstractFileLocationHandler::getOptionCallerDomains(opts);
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the string of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an SFTP transfer
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file);
        string rv = sftp.getTextFile(file);
        if (opts.encoding && opts.encoding.lwr() != rv.encoding().lwr()) {
            rv = force_encoding(rv, opts.encoding);
        }
        # the text is tagged with its encoding without a check
        return AbstractFileLocationHandler::checkTextEncoding(rv, opts.encoding_errors,
            AbstractFileLocationHandler::getRequestedLocation(scheme, location));
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an SFTP transfer
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file);
        return sftp.getFile(file);
    }

    #! Retrieves an I/O poller to retrieve a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller to retrieve the file's data

        @throw UNIMPLEMENTED the \c ssh2 module available does not support non-blocking SFTP reads;
        @c SFTPClient::startPollGetFile() was added in
        \c ssh2 2.0

        @note the remote path is used as given; unlike the blocking methods, the remote working
        directory is not changed first, as that would require a blocking operation here
    */
    private Qore::AbstractPollOperation getIoPollerForLocationImpl(string scheme, string location,
            *hash<auto> opts) {
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file, False);
        # the ssh2 module is loaded dynamically, so the module available at runtime may predate
        # non-blocking SFTP support; report that rather than failing with METHOD-DOES-NOT-EXIST
        if (!sftp.hasCallableMethod("startPollGetFile")) {
            throw "UNIMPLEMENTED", sprintf("retrieving SFTP file data with non-blocking operations requires "
                "SFTPClient::startPollGetFile(), which the ssh2 module loaded (version %y) does not provide; "
                "ssh2 2.0+ is required", get_module_hash().ssh2.version);
        }
        return sftp.startPollGetFile(file);
    }

    #! Returns a stream reader for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an SFTP transfer
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        return new StreamReader(getBinaryStreamImpl(scheme, location, opts), opts.encoding, opts.encoding_errors);
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved

        @note This method can throw any exception related to making an SFTP transfer
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file);

        StreamPipe pipe(sync_close: False);
        # the thread refers to the output stream only: with the pipe, it would keep the input stream too, and the
        # transfer would not end when the reader drops the stream before its end (qore#10323)
        PipeOutputStream os = pipe.getOutputStream();
        # the file is transferred in the background and written to the pipe as it is received
        background sub () {
            try {
                sftp.get(file, os);
                os.close();
            } catch (hash<ExceptionInfo> ex) {
                # the reader gets the error instead of the end of the data
                os.reportError(ex);
            }
        }();

        return pipe.getInputStream();
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @note This method can throw any exception related to making an SFTP transfer
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        # convert encoding if necessary
        if (opts.encoding && contents.typeCode() == NT_STRING && opts.encoding != contents.encoding()) {
            contents = convert_encoding(contents, opts.encoding);
        }
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file);
        sftp.putFile(contents, file);
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - The data written to the OutputStreamWrapper object is written in the background; to ensure that the data has
          been written to the target, call OutputStreamWrapper::waitForIo()
        - This method can throw any exception related to making an SFTP transfer
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        string file;
        object sftp = getSftpClient(scheme, location, opts, \file);

        return OutputStreamWrapper::startTransfer(sub (Qore::InputStream is) {
            FileLocationHandlerSftpInputStream data(is);
            # the server must not keep the data received until now as a complete file (qore#9760); the file is created
            # or truncated before the first read, so a file that could not be opened is not removed
            on_error {
                if (data.wasRead()) {
                    FileLocationHandlerSftp::removePartialFile(sftp, file);
                }
            }
            sftp.put(data, file);
        });
    }

    #! Removes the file of a failed upload, if the connection is still there
    private static removePartialFile(object sftp, string file) {
        try {
            if (sftp.connected()) {
                sftp.removeFile(file);
            }
        } catch (hash<ExceptionInfo> ex) {
            # the error of the upload is raised
            @debug("cannot remove the partial file %y: %s\n", file, get_ex_pos(ex));
        }
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return SftpClientLocationReadOpts;
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return SftpClientLocationOpts;
    }

    #! Returns an SFTP client for the given location
    /*
        @throw UNIMPLEMENTED the \c max_response_body_size option is given, and the \c ssh2 module available does not
        support it

        @note This method can throw any exception related to making an SFTP connection
    */
    private object getSftpClient(string scheme, string location, *hash<auto> opts, reference<string> file,
            bool change_dir = True) {
        location = scheme + "://" + location;

        hash<UrlInfo> url_info = parse_url(location);
        if (url_info.path) {
            file = basename(url_info.path);
        }
        if (!file) {
            throw "LOCATION-ERROR", sprintf("SFTP location %y missing file path", mask_diagnostic_url(location));
        }
        # dynamically load the ssh2 module
        try {
            load_module("ssh2");
        } catch (hash<ExceptionInfo> ex) {
            throw ex.err, sprintf("cannot retrieve %y with SFTP; the ssh2 module cannot be "
                "loaded: %s", mask_diagnostic_url(location), ex.desc), ex.arg;
        }
        object sftp = create_object("SFTPClient", location);
        if (opts.ssh2_private_key) {
            sftp.setKeys(opts.ssh2_private_key, opts.ssh2_public_key);
        }
        if (exists opts.max_response_body_size) {
            # the module available at runtime can be older than the limit, which must not be ignored (qore#10295)
            if (!sftp.hasCallableMethod("setMaxResponseBodySize")) {
                throw "UNIMPLEMENTED", sprintf("the \"max_response_body_size\" option of an SFTP location requires "
                    "SFTPClient::setMaxResponseBodySize() of the ssh2 module 2.2 or later; the module loaded has "
                    "version %y",
                    get_module_hash().ssh2.version);
            }
            sftp.setMaxResponseBodySize(location_int_option(location, "max_response_body_size",
                opts.max_response_body_size));
        }
        if (change_dir) {
            string dir = dirname(url_info.path);
            if (dir) {
                sftp.chdir(dir);
            }
        } else {
            # no blocking operation may be performed for a non-blocking I/O poller, so the full
            # remote path is used instead of changing the remote working directory
            file = url_info.path;
        }
        return sftp;
    }
}
}
