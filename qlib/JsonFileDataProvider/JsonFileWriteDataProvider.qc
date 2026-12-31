# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JsonFileWriteDataProvider class definition

/*  Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JsonFileDataProvider module
public namespace JsonFileDataProvider {
#! Data provider for writing standard JSON file data
/** This data provider accumulates records and writes them as a standard JSON array
    to a file or stream when @ref commit() or
    @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" is called.  Nothing is written without
    one of these calls: only the caller knows whether all records have been created.

    @par Example
    @code{.py}
    JsonFileWriteDataProvider provider({"path": "output.json", "pretty_print": True});
    provider.createRecord({"name": "Alice", "age": 30});
    provider.createRecord({"name": "Bob", "age": 25});
    provider.commit();
    @endcode

    @par Records That Are Not Written
    If there is an output path or stream, and records were created after which the data were neither written nor
    returned by any call, the destructor raises a \c JSON-FILE-WRITE-ERROR exception with the number of these records.
    It raises nothing if the provider is destroyed because of an exception that was raised after the provider was
    created, so that this exception reaches the caller unchanged.  It never raises an exception for an object of a
    derived class, as such a class can write the records itself.  Call @ref rollback() to give the records up, for
    example if the error of their source is handled before the provider is destroyed:
    @code{.py}
    JsonFileWriteDataProvider provider({"path": "output.json"});
    try {
        map provider.createRecord($1), source;
        provider.commit();
    } catch (hash<ExceptionInfo> ex) {
        # no file is written, and the destructor raises no exception
        provider.rollback();
        printf("no output: %s: %s\n", ex.err, ex.desc);
    }
    @endcode

    @note
    - The records of a copy that were created with the original are only reported by the original
    - The same applies to a provider that was made by deserialization: if it is destroyed without @ref commit() or
      @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()", the records that it was made with are
      not written, and it raises no exception for them, also if the original gave them up with @ref rollback() or does
      not exist any more
*/
public class JsonFileWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "jsonwrite",
            "desc": "JSON file data provider for writing standard JSON files",
            "type": "JsonFileWriteDataProvider",
            "supports_create": True,
            "supports_request": False,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "Output file path",
                "short_desc": "The path to the JSON output file",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The filesystem path or location URL for the output JSON data file; mutually "
                    "exclusive with `stream`; resolved with a call to "
                    "[FileLocationHandler::getOutputStreamForLocation()]("
                    "https://qoretechnologies.com/manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a9d1ca411ea23126280b9d2e4b4b3ede9)",
                "example_value": "/tmp/output.json",
                "exclusive_with": ("stream",),
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Output stream",
                "short_desc": "An output stream object for the JSON data",
                "type": AbstractDataProviderType::get(new Type("OutputStream")),
                "desc": "An output stream to write JSON data to; mutually exclusive with `path`",
                "exclusive_with": ("path",),
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Encoding",
                "short_desc": "Character encoding for the output",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The character encoding to use when writing the output (default: `UTF-8`)",
                "default_value": DefaultEncoding,
                "example_value": "UTF-8",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "UTF-8",
                        "display_name": "UTF-8",
                        "desc": "UTF-8 encoding (recommended)",
                    },
                    <AllowedValueInfo>{
                        "value": "UTF-16",
                        "display_name": "UTF-16",
                        "desc": "UTF-16 encoding",
                    },
                    <AllowedValueInfo>{
                        "value": "ISO-8859-1",
                        "display_name": "ISO-8859-1",
                        "desc": "Latin-1 encoding",
                    },
                    <AllowedValueInfo>{
                        "value": "US-ASCII",
                        "display_name": "US-ASCII",
                        "desc": "US-ASCII encoding",
                    },
                ),
            },
            "pretty_print": <DataProviderOptionInfo>{
                "display_name": "Pretty print",
                "short_desc": "Format JSON with indentation",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True` (default), the JSON output is formatted with indentation for readability; "
                    "if `False`, the output is compact with no extra whitespace",
                "default_value": True,
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Yes",
                        "short_desc": "Pretty-print with indentation",
                        "desc": "Format the JSON output with indentation for readability",
                        "value": True,
                    },
                    <AllowedValueInfo>{
                        "display_name": "No",
                        "short_desc": "Compact output",
                        "desc": "Write compact JSON output with no extra whitespace",
                        "value": False,
                    },
                ),
            },
        };
    }

    private {
        #! The output file path, if any
        *string path;

        #! The output stream, if any
        *Qore::OutputStream output_stream;

        #! The encoding
        string encoding;

        #! Pretty-print flag
        bool pretty_print;

        #! Accumulated records
        list<hash<auto>> records = ();

        #! Whether the data has been committed
        bool committed = False;
    }

    private:internal {
        #! Opens the location of the \c path option with the access of the code that created the provider
        /** A provider that was deserialized has none, and it is not used if a derived class has changed the path:
            the code that writes opens the location then, with @ref creator_url_mode as a floor
        */
        transient *code<OutputStreamWrapper()> opener;

        #! The path that @ref opener opens
        transient *string prepared_path;

        #! The URL parse mode of the code that created or deserialized the provider
        /** The location is read in at least this mode; it is not serialized, and a derived class cannot set it
        */
        transient UrlParseMode creator_url_mode = get_url_parse_mode();

        #! The number of records that the destructor does not report
        /** They are in data that were generated for a call, were given up, or belong to another object: when a provider
            is deserialized, @ref records is restored before this is initialized
        */
        transient int known_records = records.size();

        #! The number of exceptions that were already active when the provider was created and are still active
        /** They do not lead to the destruction of the provider: it is created and destroyed while they unwind, for
            example in an \c on_error statement
        */
        transient int exception_count = active_exception_count();

        #! The thread that created the provider; @ref exception_count applies only to it
        transient int exception_tid = gettid();
    }

    #! Creates the provider from constructor options
    /** @param options provider options as a generic hash

        @throw JSON-FILE-WRITE-ERROR if conflicting options are given
        @throw FILESYSTEM-ACCESS-DENIED the file-system policy in force does not allow the local file of \c path
    */
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("JSON-FILE-WRITE-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("JSON-FILE-WRITE-ERROR", "cannot provide both `stream` and `path` options; use "
                    "either one or the other");
            }
            path = copts.path;
            # the file-system policy in force is applied to a local file already now, but only if this has a value; the
            # parse options of the code that opens the output are not checked again then: those of the creator count
            bool local = False;
            opener = FileLocationHandler::prepareOutputStreamForLocation(path, \local);
            prepared_path = path;
        } else if (copts.stream) {
            output_stream = copts.stream;
        }
        encoding = copts.encoding ?? DefaultEncoding;
        pretty_print = copts.pretty_print ?? True;
    }

    #! Copies the provider
    /** Both have the same records then, and the same output stream, if any
    */
    copy(JsonFileWriteDataProvider old) {
        setKnown();
        exception_count = active_exception_count();
        exception_tid = gettid();
    }

    #! Destroys the provider; nothing is written
    /** @throw JSON-FILE-WRITE-ERROR there is an output path or stream, and records were created after which the data were
        neither written nor returned by any call, and which were not given up with @ref rollback(); not raised for an
        object of a derived class, nor if an exception raised after the creation of the provider is active in the
        current thread, or any exception if another thread created the provider

        @note if the provider and its records were created while an older exception was active, for example in an
        \c on_error statement, and no method that creates or writes records was called after that exception was
        handled, a new exception cannot be told from the older one: the exception of the destructor is then added to it
    */
    destructor() {
        int lost = records.size() - known_records;
        if (lost <= 0 || !(exists path || exists output_stream)) {
            return;
        }
        # an exception that ends the scope of the provider must reach the caller alone (qore#9761); exceptions are
        # counted for each thread.  A derived class can have written the records, also one without a method of its own:
        # in its constructor, or with a closure or an object in a member
        if (active_exception_count() <= (gettid() == exception_tid ? exception_count : 0)
            && Class::getClass(self).getPathName() == "JsonFileDataProvider::JsonFileWriteDataProvider") {
            throw "JSON-FILE-WRITE-ERROR", sprintf("%d record%s created with data provider %y %s lost: the provider "
                "was destroyed without a call to commit() or finishCreate() after the last record was created; call "
                "rollback() to discard records", lost, lost == 1 ? "" : "s", getName(), lost == 1 ? "is" : "are");
        }
    }

    #! Returns the data provider name
    string getName() {
        # the location is given with any password masked (qore#9022)
        return path ? get_masked_url(path) : "jsonwrite";
    }

    #! Returns the data provider description
    *string getDesc() {
        if (path) {
            # the location is given with any password masked (qore#9022)
            return sprintf("JSON file data provider for output file: %s", get_masked_url(path));
        }
        return "JSON file data provider for writing";
    }

    #! Creates the given record in the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (exception_count) {
            updateExceptionCount();
        }
        if (keep_limited) {
            keepValue("json-file-write", rec);
            on_error cancelKeptRecord();
            records += rec;
            acceptKeptRecord();
            return rec;
        }
        records += rec;
        return rec;
    }

    #! Writes all accumulated records to the output
    /** Serializes all accumulated records as a JSON array and writes it to the configured output; without any records,
        an empty array is written.  All errors of the output are raised, also those of a transfer in the background,
        such as an HTTP error response.  If the call fails, the location of the \c path option does not get a part of
        the data as complete data (see @ref filelocationhandler_cancel), with two exceptions: a server can keep a part
        of a failed \c ftp(s):// upload, and data already added to a local file with the \c append option stay there.

        Each call writes the array of all records, also those written before:
        - with the \c path option, it is written to the location again; also a failed call can be repeated
        - with the \c stream option, the stream is closed after the array, so that another call only succeeds if the
          stream can be used after it was closed.  If writing to the stream fails, it may have a part of the array: only
          the code that owns the stream can know whether the call can be repeated

        Without the \c path and \c stream options, nothing is written; call @ref getData() or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" to get the data.

        A record that is created by code of the output while this method writes needs another call.

        The records stay in memory until the provider ends.
    */
    commit() {
        updateExceptionCount();
        binary json_data = getJsonData();
        if (exists path) {
            ProviderOutputStream::writeAll(prepared_path == path ? opener() : openChangedPath(path), json_data,
                sub () { committed = True; });
        } else if (exists output_stream) {
            # code of the stream can delete the provider
            Qore::OutputStream stream = output_stream;
            stream.write(json_data);
            if (stream instanceof OutputStreamWrapper) {
                OutputStreamWrapper location = cast<OutputStreamWrapper>(stream);
                {
                    # another call must not add the array again and complete both
                    on_error {
                        location.cancel($1);
                    }
                    location.close();
                }
                # raises the error of a transfer in the background
                location.waitForIo();
            } else {
                stream.close();
            }
        }
        committed = True;
    }

    #! Opens a path that has no prepared opener: that of a deserialized provider or a path that a derived class set
    /** The location is read in at least the URL parse mode of the code that created or deserialized the provider
    */
    private:internal OutputStreamWrapper openChangedPath(string location) {
        return call_with_url_parse_mode_floor(creator_url_mode, OutputStreamWrapper sub () {
            return FileLocationHandler::getOutputStreamForLocation(location);
        });
    }

    #! Gives up the records created until now: the destructor does not report them
    /** Nothing is written.  Call this method if not all records can be created and the error is handled before the
        provider is destroyed.  The records are not removed: a later @ref commit() or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" writes them.

        @since %JsonFileDataProvider 1.3
    */
    rollback() {
        setKnown();
    }

    #! Completes the create operations: writes the JSON array to its path or stream, if any
    /** @return the generated JSON array and the number of records in it, if there is no output path or stream;
        otherwise no value is returned

        @throw JSON-FILE-WRITE-ERROR if writing fails
    */
    private *hash<GeneratedDataInfo> finishCreateImpl() {
        if (exists path || exists output_stream) {
            commit();
            return;
        }
        committed = True;
        return <GeneratedDataInfo>{
            "data": getJsonData(),
            "record_count": records.size(),
        };
    }

    #! Returns the accumulated data as binary JSON
    /** @return the JSON array of all accumulated records as binary data
    */
    binary getData() {
        return getJsonData();
    }

    #! Returns an open record type because JSON records can contain arbitrary fields
    /** @param search_options ignored

        @return @ref NOTHING to represent an open record shape
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return NOTHING;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! The destructor does not report the records created until now
    private:internal setKnown() {
        known_records = records.size();
    }

    #! Forgets exceptions that were active when the provider was created and have been handled since
    private:internal updateExceptionCount() {
        if (gettid() == exception_tid) {
            exception_count = min(exception_count, active_exception_count());
        }
    }

    #! Generates JSON binary data from accumulated records
    /** @return the JSON data as binary
    */
    private binary getJsonData() {
        # another thread or code of the output can create records meanwhile
        list<hash<auto>> l = records;
        known_records = l.size();
        string json_str;
        if (pretty_print) {
            json_str = make_json(l, JGF_ADD_FORMATTING);
        } else {
            json_str = make_json(l);
        }
        return binary(json_str);
    }
}
}
