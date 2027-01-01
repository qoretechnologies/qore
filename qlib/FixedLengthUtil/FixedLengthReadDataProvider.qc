# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FixedLengthReadDataProvider.qc Qore user module for working with files with fixed lines length

/*  FixedLengthReadDataProvider Copyright 2015 - 2026 Qore Technologies, s.r.o.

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

#! The FixedLengthUtil namespace contains all the definitions in the FixedLengthUtil module
public namespace FixedLengthUtil {
#! Provides a data provider for reading fixed-length files
/** Supports generic record search operators and options. A path is opened at construction and reopened for
    each search in the searching thread. A stream can be searched only once, and so can a path that can be read only
    once, such as a named pipe, which is not reopened. A second search raises \c FIXEDLENGTHREADDATAPROVIDER-ERROR.

    A search of a supplied stream from another thread raises \c ITERATOR-THREAD-ERROR and leaves the
    stream available for the thread that created the provider.
*/
public class FixedLengthReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "FixedLengthReadDataProvider",
            "supports_read": True,
            "has_record": True,
            "supports_search_expressions": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions,
            "expressions": AbstractDataProvider::GenericExpressions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "Input location",
                "short_desc": "The location of the input file",
                "type": AbstractDataProviderType::get(StringType, NOTHING, {
                    DTT_FromLocation: True,
                }),
                "desc": "The path to the fixed-length data; mutually exclusive with \"stream\"; resolved with a call "
                    "to "
                    "[FileLocationHandler::getBinaryStreamFromLocation()](https://qoretechnologies.com/manual/qorus/"
                    "current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html#a29c2338efc901a6b8f24542505e2a094)",
                "exclusive_with": ("stream",),
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Input stream",
                "short_desc": "An input stream object for fixed-length data",
                "type": AbstractDataProviderType::get(new Type("InputStream")),
                "desc": "The input stream for fixed-length data; mutually exclusive with \"path\"",
                "exclusive_with": ("path",),
            },
            "spec": <DataProviderOptionInfo>{
                "display_name": "Record descriptions",
                "short_desc": "The fixed-length record specification hash",
                "type": AbstractDataProviderType::get(AutoHashType),
                "desc": "The fixed-length record specification hash",
                "required": True,
            },
            "date_format": <DataProviderOptionInfo>{
                "display_name": "Date format",
                "short_desc": "The default mask for date value input parsing",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The default date format for parsing `date` fields; see "
                    "[Date Mask Format](https://qoretechnologies.com/manual/qorus/current/qore/lang/html/"
                    "group__date__and__time__functions.html#date_mask) for more information on this option "
                    "(ex: `DD/MM/YYYY HH:mm:SS`)",
                "example_value": "DD/MM/YYYY HH:mm:SS",
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Input character encoding",
                "short_desc": "The Character encoding for the input file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Character encoding for the input file (and output data)",
                "default_value": "UTF-8",
            },
            "encoding_errors": EncodingErrorsOptionInfo,
            "eol": <DataProviderOptionInfo>{
                "display_name": "End of line chars",
                "short_desc": "The end of line / record character(s)",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The end of line character(s); if not specified, then the end-of-line characters will be "
                    "auto detected",
            },
            "ignore_empty": <DataProviderOptionInfo>{
                "display_name": "Ignore empty lines",
                "short_desc": "If true, empty lines will be ignored",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `true`, empty lines are skipped; if `false` (the default), an empty line is read as a "
                    "record and fails unless the specification has a record type that matches it",
                "default_value": False,
            },
            "number_format": <DataProviderOptionInfo>{
                "display_name": "Number format",
                "short_desc": "The default number format for parsing int, float, and number fields",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The default format for `int`, `float`, and `number` fields as a string giving the thousands "
                    "separator character followed by the decimal separator character (ex: `.,` for "
                    "continental-European-style numbers)",
                "example_value": ".,",
            },
            "timezone": <DataProviderOptionInfo>{
                "display_name": "Timezone region",
                "short_desc": "The timezone region to use when parsing dates",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The timezone region to use when parsing dates (ex: `Europe/Prague`); see "
                    "[TZ indentifier](https://en.wikipedia.org/wiki/List_of_tz_database_time_zones) for valid values",
                "example_value": "Europe/Prague",
            },
        };

        #! iteration option list
        const list<string> FixedLengthReadOptionList = keys (ConstructorOptions - ("path", "stream", "spec"));
    }

    private {
        *code new_iterator;
        *FixedLengthAbstractIterator stream_iterator;
        # makes the iterator over the stream that the constructor opened on a path that can be read only once, in the
        # thread that searches
        *code<FixedLengthAbstractIterator()> make_stream_iterator;
        int stream_tid;
        *string object_name;
        *hash<string, AbstractDataField> record_type;
    }

    #! Creates the FixedLengthReadDataProvider with the input data path, the record specifications, and optionally an option hash
    /** @param path the input file to iterate
        @param spec Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts a hash of options; see @ref fixedlengthglobals for more information

        @throw FIXED-LENGTH-UTIL-INVALID-SPEC invalid record specification; invalid type or missing field length
    */
    constructor(string path, hash<auto> spec, *hash<auto> opts) {
        # the path is the creator's input (qore#7806)
        check_creator_file_access("the path of a fixed-length read data provider");
        object_name = path;
        InputStream is = new FileInputStream(path);
        code<FixedLengthAbstractIterator()> make = FixedLengthAbstractIterator sub () {
            # as FixedLengthFileIterator reads the path
            return new FixedLengthIterator(new InputStreamLineIterator(is, opts.encoding, opts.eol, True,
                DefaultStreamBufferSize, opts.encoding_errors), spec, opts - "encoding");
        };
        record_type = make().getRecordType();
        *string type = hstat(path).type;
        if (exists type && type != "REGULAR" && type != "DIRECTORY") {
            # opening a pipe again would wait for another writer and lose what was written to this stream
            make_stream_iterator = make;
            return;
        }
        new_iterator = FixedLengthAbstractIterator sub () {
            return new FixedLengthFileIterator(path, spec, opts);
        };
    }

    #! Creates the FixedLengthReadDataProvider with the string input data stream, the record specifications, and optionally an option hash
    /** @param stream the string input stream to iterate
        @param spec Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts a hash of options; see @ref fixedlengthglobals for more information

        @throw FIXED-LENGTH-UTIL-INVALID-SPEC invalid record specification; invalid type or missing field length
    */
    constructor(StringInputStream stream, hash<auto> spec, *hash<auto> opts) {
        setInputInfo(new FixedLengthIterator(stream, spec, opts));
    }

    #! Creates the FixedLengthReadDataProvider from a binary input data stream, the record specifications, and optionally an option hash
    /** @param stream the input stream to iterate
        @param encoding the encoding of the string data in the binary input stream
        @param spec Fixed-length line specification; see @ref fixedlengthspec for more information
        @param opts a hash of options; see @ref fixedlengthglobals for more information

        @throw FIXED-LENGTH-UTIL-INVALID-SPEC invalid record specification; invalid type or missing field length
    */
    constructor(InputStream stream, *string encoding, hash<auto> spec, *hash<auto> opts) {
        setInputInfo(new FixedLengthIterator(stream, encoding, spec, opts));
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("CONSTRUCTOR-ERROR", "cannot provide both \"stream\" and \"path\" options; use either one or the other");
            }
            UrlParseMode creator_url_mode = get_url_parse_mode();
            code<InputStream()> open = InputStream sub () {
                return call_with_url_parse_mode_floor(creator_url_mode, InputStream sub () {
                    return FileLocationHandler::getBinaryStreamFromLocation(copts.path);
                });
            };
            code make = FixedLengthAbstractIterator sub (InputStream input) {
                return new FixedLengthIterator(input, copts.encoding, copts.spec,
                    copts{FixedLengthReadOptionList} - "encoding");
            };
            InputStream is = open();
            record_type = make(is).getRecordType();
            if (FileLocationHandler::isReadOnceLocation(copts.path)) {
                # opening a pipe again would wait for another writer and lose what was written to this stream
                make_stream_iterator = FixedLengthAbstractIterator sub () { return make(is); };
                return;
            }
            new_iterator = FixedLengthAbstractIterator sub () { return make(open()); };
            return;
        }
        if (copts.stream) {
            setInputInfo(new FixedLengthIterator(copts.stream, copts.encoding, copts.spec,
                copts{FixedLengthReadOptionList} - "encoding"));
            return;
        }
        new_iterator = FixedLengthAbstractIterator sub () {
            return new FixedLengthIterator(new StringInputStream(source: ""), copts.spec, copts{FixedLengthReadOptionList});
        };
        setInputInfo(new_iterator());
    }

    # The specification determines the type. Only a supplied stream needs its initial iterator kept.
    private setInputInfo(FixedLengthAbstractIterator input) {
        record_type = input.getRecordType();
        if (!new_iterator) {
            stream_tid = gettid();
            stream_iterator = input;
        }
    }

    private synchronized FixedLengthAbstractIterator takeStreamIterator() {
        if (make_stream_iterator) {
            code<FixedLengthAbstractIterator()> make = remove make_stream_iterator;
            return make();
        }
        if (!stream_iterator) {
            throw "FIXEDLENGTHREADDATAPROVIDER-ERROR", sprintf("%s was made from a stream, which can be searched only once",
                getName());
        }
        # Refuse a foreign thread before handing out the owner's only iterator.
        if (gettid() != stream_tid) {
            throw "ITERATOR-THREAD-ERROR", "the stream must be searched in the thread that created the provider";
        }
        FixedLengthAbstractIterator input = stream_iterator;
        remove stream_iterator;
        return input;
    }

    private DefaultRecordIterator<hash<auto>> getSearchRecordIterator(auto where_cond, *hash<auto> search_options,
            *string subrecord) {
        FixedLengthAbstractIterator input = new_iterator ? new_iterator() : takeStreamIterator();
        return new DefaultRecordIterator<hash<auto>>(input, where_cond, search_options, input.getRecordType(), subrecord);
    }

    #! Returns the object name
    string getName() {
        return object_name ?? sprintf("stream %s", self.uniqueHash());
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return getSearchRecordIterator(where_cond, search_options, "record");
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        return getSearchRecordIterator(where_cond, search_options);
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return record_type;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! The conditions of searches are evaluated here, with the generic expressions
    private bool evaluatesSearchConditions() {
        return True;
    }
}
}
