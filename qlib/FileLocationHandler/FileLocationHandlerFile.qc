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
#! The class for handling "file://" locations
class FileLocationHandlerFile inherits AbstractFileLocationHandler {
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
                "default_value": 0644,
                "desc": "file permissions (default: 0664)",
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
        return FileLocationHandlerFile::callMasked(location, string sub (string path) {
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
        return FileLocationHandlerFile::callMasked(location, binary sub (string path) {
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
        return FileLocationHandlerFile::callMasked(location, Qore::AbstractPollOperation sub (string path) {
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
        return FileLocationHandlerFile::callMasked(location, hash<FileResourceResult> sub (string path) {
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
    */
    private Qore::AbstractPollOperation<hash<FileResourceResult>> getResourcePollerImpl(string scheme,
            string location, *hash<auto> opts) {
        return FileLocationHandlerFile::callMasked(location,
                Qore::AbstractPollOperation<hash<FileResourceResult>> sub (string path) {
            hash<FileResourceInfo> info = FileLocationHandlerFile::getFileResourceInfo(scheme, location, path);
            File f();
            AbstractPollOperation op;
            try {
                op = f.startPollRead(path, False, opts.max_file_len ?? -1);
            } catch (hash<ExceptionInfo> ex) {
                # a file that cannot be opened is reported exactly as a blocking read reports it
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

    #! Calls the code with the path of the location and masks the location in the error that it raises
    /** The error of a file that cannot be opened or read gives its path as is.  A path that the display rule of
        @ref Qore::get_masked_url() "get_masked_url()" would change can hold a password, as can a URL with a typo
        that has no scheme-shaped prefix, which is a local file path (see @ref filelocationhandler_schemes), so the
        location and the path are replaced with \c "<masked>" wherever they occur in the message or in a string of
        the argument of the error (qore#9022).  The errors of other paths are not changed.

        @param location the location string without the scheme and options
        @param c the code to call with the path of the location, after environment variable substitution

        @return the value returned by \a c
    */
    private static auto callMasked(string location, code c) {
        string path = location;
        try {
            path = substitute_env_vars(location);
            return c(path);
        } catch (hash<ExceptionInfo> ex) {
            # the texts to mask, the longer first, so that one that holds the other is masked whole
            list<string> hidden = select (location, path), get_masked_url($1) != $1;
            if (!hidden) {
                rethrow;
            }
            hidden = sort_descending(hidden, int sub (string l, string r) { return l.size() <=> r.size(); });
            throw ex.err, FileLocationHandlerFile::maskValue(ex.desc, hidden),
                FileLocationHandlerFile::maskValue(ex.arg, hidden);
        }
    }

    #! Returns the value with each of the texts replaced with \c "<masked>" in its strings
    private static auto maskValue(auto value, list<string> hidden) {
        switch (value.typeCode()) {
            case NT_STRING: {
                string str = value;
                foreach string text in (hidden) {
                    str = replace(str, text, "<masked>");
                }
                return str;
            }
            case NT_LIST:
                return map FileLocationHandlerFile::maskValue($1, hidden), value;
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (value.pairIterator()) {
                    rv{FileLocationHandlerFile::maskValue(i.key, hidden)} =
                        FileLocationHandlerFile::maskValue(i.value, hidden);
                }
                return rv;
            }
        }
        return value;
    }

    #! Returns the resource information for a local file
    private static hash<FileResourceInfo> getFileResourceInfo(string scheme, string location, string path) {
        return <FileResourceInfo>{
            # a file location is a literal path; an "@" in it never separates user information
            "requested_location": scheme + "://" + location,
            "effective_location": AbstractFileLocationHandler::getFileUri(path),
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
        return FileLocationHandlerFile::callMasked(location, Qore::InputStream sub (string path) {
            return new FileInputStream(path, opts.stream_read_io_timeout, opts.stream_nonblock_open);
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
        FileLocationHandlerFile::callMasked(location, sub (string path) {
            File f();
            int open_flags = O_CREAT | O_WRONLY | (opts.append ? O_APPEND : O_TRUNC);
            int file_permissions = opts.file_permissions;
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
        - OutputStream::close() must be called to close the stream after writing terminates in order to avoid a
          deadlock
        - Supports environment variable substitution in \a location
    */
    private OutputStreamWrapper getOutputStreamImpl(string scheme, string location, *hash<auto> opts) {
        return FileLocationHandlerFile::callMasked(location, OutputStreamWrapper sub (string path) {
            return new OutputStreamWrapper(new FileOutputStream(path, opts.append, opts.file_permissions,
                opts.encoding), new WaitGroup());
        });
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
