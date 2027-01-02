# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FileLocationHandlerFile.qc module for returning file data from a URL-like location string

/*  FileLocationHandlerFile Copyright 2021 - 2026 Qore Technologies, s.r.o.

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
#! Writes to a local file and removes an incomplete one
class FileLocationHandlerFileOutputStreamWrapper inherits OutputStreamWrapper {
    private:internal {
        #! The absolute path of the file
        string path;

        #! The file that the stream has opened; it is only removed if it is still this one
        *hash<StatInfo> file;
    }

    #! Opens the file
    constructor(string path, *bool append, int file_permissions, *string encoding)
            : OutputStreamWrapper(new FileOutputStream(path, append, file_permissions, encoding), new WaitGroup()) {
        self.path = path;
        try {
            if (!absolute_path(path)) {
                self.path = getcwd() + DirSep + path;
            }
            # the file that a symbolic link refers to is removed, not the link; the number of links followed is limited
            for (int i = 0; i < 40 && is_link(self.path); ++i) {
                string target = readlink(self.path);
                self.path = absolute_path(target) ? target : dirname(self.path) + DirSep + target;
            }
            file = hstat(self.path);
        } catch (hash<ExceptionInfo> ex) {
            # the code may write the file, but not look at it: a cancelled write cannot remove it then
            @debug("cannot look at the output file: %s\n", get_ex_pos(ex));
        }
    }

    #! Closes the file and removes it, unless it had content before that the stream has appended to
    private cancelImpl(hash<ExceptionInfo> ex) {
        # the file is removed also if it cannot be closed, for example in another thread
        on_exit removeFile();
        getStream().close();
    }

    #! Closes the file; it is kept if all writes were successful
    /** Data written with successful writes were always kept in a file, also without @ref close()
    */
    private dropImpl() {
        if (writeFailed()) {
            cancel();
        }
    }

    #! Removes the file if it is the regular file that the stream has opened and that had no content then
    private:internal removeFile() {
        *hash<StatInfo> now = hstat(path);
        # never a device, a pipe or a file that has replaced the one written to
        if (now && file && !file.size && now.type == "REGULAR" && now.dev == file.dev && now.inode == file.inode) {
            unlink(path);
        }
    }
}

#! The class for handling "file://" locations
class FileLocationHandlerFile inherits AbstractFileLocationHandler {
    private:internal {
        #! the mode of a file that the handler creates, the default value of the \c file_permissions option
        const DefaultFilePermissions = 0644;
    }

    public {
        #! Valid common file location options
        /**
        */
        const FileLocationOpts = {
            "encoding": <FileHandlerOptionInfo>{
                "type": "string",
                "desc": "the encoding of the file's data (read / write)",
            },
            "max_file_len": <FileHandlerOptionInfo>{
                "type": "int",
                "default_value": -1,
                "desc": "maximum length of files (read / write)",
            },
        };

        #! Valid common file location options
        /**
        */
        const FileLocationReadOpts = FileLocationOpts + {
            "encoding_errors": EncodingErrorsOption,
            "stream_read_io_timeout": <FileHandlerOptionInfo>{
                "type": "int",
                "default_value": 60000,
                "desc": "the default I/O timeout for stream operations, default is 60 seconds",
            },
            "stream_nonblock_open": <FileHandlerOptionInfo>{
                "type": "bool",
                "default_value": False,
                "desc": "if `True` then the stream will be opened in nonblocking mode (default `False`)",
            },
        };

        #! Valid file location write options
        /**
        */
        const FileLocationWriteOpts = FileLocationOpts + {
            "append": <FileHandlerOptionInfo>{
                "type": "bool",
                "default_value": False,
                "desc": "if true the file will be appended, otherwise it will be truncated (the default)",
            },
            "file_permissions": <FileHandlerOptionInfo>{
                "type": "int",
                "default_value": DefaultFilePermissions,
                "desc": "file permissions, as an int such as the octal 0660 (default: 0644)",
            },
        };
    }

    #! The file system for the code that calls it (qore#6959)
    private int getCallerDomainsImpl(string scheme, *hash<auto> opts) {
        return DOM_FILESYSTEM;
    }

    #! Retrieves a text file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the string of the file's contents, if it can be retrieved

        @throw FILE-READ-ERROR an I/O or other error occurred when reading the file

        @note Supports environment variable substitution in \a location
    */
    private string getTextFileImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, string sub (string path) {
            return ReadOnlyFile::readTextFile(path, opts.encoding, opts.max_file_len, opts.encoding_errors);
        });
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the binary data of the file's contents, if it can be retrieved

        @throw FILE-READ-ERROR an I/O or other error occurred when reading the file

        @note Supports environment variable substitution in \a location
    */
    private binary getBinaryFileImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, binary sub (string path) {
            return ReadOnlyFile::readBinaryFile(path, opts.max_file_len);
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
        return AbstractFileLocationHandler::callMasked(location, Qore::AbstractPollOperation sub (string path) {
            File f();
            return f.startPollRead(path);
        });
    }

    #! Retrieves a resource and its metadata from the given location
    /** The effective location is the absolute \c file:// URI of the file read; see
        @ref FileLocationHandler::AbstractFileLocationHandler::getFileUri() "AbstractFileLocationHandler::getFileUri()"

        @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return the resource's data and metadata

        @throw FILE-READ-ERROR an I/O or other error occurred when reading the file

        @note Supports environment variable substitution in \a location

        @since FileLocationHandler 3.0
    */
    private hash<FileResourceResult> getResourceImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, hash<FileResourceResult> sub (string path) {
            return <FileResourceResult>{
                "data": ReadOnlyFile::readBinaryFile(path, opts.max_file_len),
                "info": FileLocationHandlerFile::getFileResourceInfo(scheme, location, path),
            };
        });
    }

    #! Retrieves an I/O poller to retrieve a resource and its metadata from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an I/O poller whose output is the resource's data and metadata

        @note Supports environment variable substitution in \a location

        @since FileLocationHandler 3.0

        @throw FILE-OPEN2-ERROR opening the file failed with an operating system error number
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location,
                Qore::AbstractPollOperation<hash<FileResourceResult>> sub (string path) {
            hash<FileResourceInfo> info = FileLocationHandlerFile::getFileResourceInfo(scheme, location, path);
            File f();
            AbstractPollOperation op;
            try {
                op = f.startPollRead(path, False, opts.max_file_len ?? -1);
            } catch (hash<ExceptionInfo> ex) {
                # a file that cannot be opened is reported exactly as a blocking read reports it; the path in the
                # message is masked by callMasked() if it may hold a password
                if (ex.err == "FILE-OPEN-ERROR" && ex.arg.intp()) {
                    throw "FILE-OPEN2-ERROR", sprintf("cannot open '%s': %s", path, strerror(ex.arg)), ex.arg;
                }
                rethrow;
            }
            return new FileResourcePollOperation(op, hash<FileResourceResult> sub (auto output) {
                return <FileResourceResult>{
                    "data": FileResourcePollOperation::getBinaryOutput(output),
                    "info": info,
                };
            });
        });
    }

    #! Returns the resource information for a local file
    /** The effective location is left out for code that may not receive the values of the host if environment variables
        were replaced in the location
    */
    private static hash<FileResourceInfo> getFileResourceInfo(string scheme, string location, string path) {
        return <FileResourceInfo>{
            # a file location is a literal path; an "@" in it never separates user information
            "requested_location": scheme + "://" + location,
            "effective_location": location == path || SandboxManager::callerMayReceiveHostSecrets()
                ? AbstractFileLocationHandler::getFileUri(path)
                : NOTHING,
        };
    }

    #! Returns a stream reader for the file's data at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return a stream reader for the file's contents, if it can be retrieved

        @note Supports environment variable substitution in \a location
    */
    private Qore::StreamReader getStreamReaderImpl(string scheme, string location, *hash<auto> opts) {
        return new StreamReader(getBinaryStreamImpl(scheme, location, opts), opts.encoding, opts.encoding_errors);
    }

    #! Retrieves a binary file from the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return an input stream of the file's contents, if it can be retrieved

        @note Supports environment variable substitution in \a location
    */
    private Qore::InputStream getBinaryStreamImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, Qore::InputStream sub (string path) {
            return new FileInputStream(path, opts.stream_read_io_timeout, opts.stream_nonblock_open);
        });
    }

    #! Returns @ref True if the file is neither a regular file nor a directory, such as a named pipe
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts read options

        @return @ref True if the file exists and its data can be read only once

        @since %FileLocationHandler 3.27
    */
    private bool isReadOnceImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, bool sub (string path) {
            *string type = hstat(path).type;
            return exists type && type != "REGULAR" && type != "DIRECTORY";
        });
    }

    #! Writes data to a file at the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param contents the file's contents
        @param opts write options

        @note Supports environment variable substitution in \a location
    */
    private writeFileImpl(string scheme, string location, data contents, *hash<auto> opts) {
        if (opts.max_file_len > 0 && contents.size() > opts.max_file_len) {
            throw "FILE-WRITE-ERROR", sprintf("the file's size (%d bytes) exceeds max_file_len = %d", contents.size(),
                opts.max_file_len);
        }
        AbstractFileLocationHandler::callMasked(location, sub (string path) {
            File f();
            int open_flags = O_CREAT | O_WRONLY | (opts.append ? O_APPEND : O_TRUNC);
            # the declared default when the option is left out, as for a handler called without a location string,
            # which is given only the options of its caller (qore#8909)
            int file_permissions = opts.file_permissions ?? DefaultFilePermissions;
            f.open2(path, open_flags, file_permissions, opts.encoding);
            f.write(contents);
        });
    }

    #! Returns an output stream for writing data to the given location
    /** @param scheme the scheme being used
        @param location the location string without the scheme
        @param opts write options

        @return an output stream for writing to the file

        @note
        - Call OutputStreamWrapper::close() when all data have been written, or OutputStreamWrapper::cancel() if they
          cannot be, for example because their source failed; see @ref filelocationhandler_cancel
        - Supports environment variable substitution in \a location
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        return AbstractFileLocationHandler::callMasked(location, FileLocationHandlerFile::fileOpener(opts));
    }

    #! Returns the same opener with environment substitution done at provider construction
    /** The caller and the options are checked as in getOutputStream()
    */
    code<OutputStreamWrapper()> prepareFileOutput(string location, *hash<auto> opts, bool check_policy = False) {
        check_creator_file_access("the output file location");
        opts = FileLocationHandler::checkOptions("file://" + location, self, opts, False, False, False);
        return AbstractFileLocationHandler::prepareMaskedOutput(location, FileLocationHandlerFile::fileOpener(opts),
            check_policy);
    }

    private static code<OutputStreamWrapper(string)> fileOpener(*hash<auto> opts) {
        return OutputStreamWrapper sub (string path) {
            return new FileLocationHandlerFileOutputStreamWrapper(path, opts.append,
                opts.file_permissions ?? DefaultFilePermissions, opts.encoding);
        };
    }

    #! Gets supported read options
    /** @return supported read options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getReadOptionsImpl() {
        return FileLocationReadOpts;
    }

    #! Gets supported write options
    /** @return supported write options
    */
    private hash<string, hash<FileHandlerOptionInfo>> getWriteOptionsImpl() {
        return FileLocationWriteOpts;
    }
}
}
