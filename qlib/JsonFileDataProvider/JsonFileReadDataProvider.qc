# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JsonFileReadDataProvider class definition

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
# keeps the object that counts the data of the records for a limit as long as the records
class JsonFileRecordIterator inherits DefaultRecordIterator {
    private:internal {
        # a copy of the iterator has the same object
        transient *object kept;
    }

    constructor(object kept, AbstractIterator i, *hash<auto> where_cond, *hash<auto> search_options)
            : DefaultRecordIterator(i, where_cond, search_options) {
        self.kept = kept;
    }
}

#! Data provider for reading standard JSON file data
/** This data provider allows reading standard JSON data from files, streams, or strings
    using the DataProvider API.

    The JSON data may be:
    - An array of objects: each element is iterated as a separate record
    - A single object: returned as one record
    - An array of non-object values: each element is wrapped in \c {"value": element}

    The text read from a file or a stream is checked in its encoding: the \c encoding_errors option says what text
    that is not valid gives (\c "raise", the default, raises \c INVALID-ENCODING; see @ref encoding_errors); text
    kept with \c "keep" is parsed by @ref Qore::Json::parse_json() "parse_json()", which raises \c INVALID-ENCODING
    for it

    @par Example
    @code{.py}
    JsonFileReadDataProvider provider({"path": "data.json"});
    AbstractDataProviderRecordIterator i = provider.searchRecords();
    map printf("Record: %y\n", $1), i;
    @endcode
*/
public class JsonFileReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "jsonread",
            "desc": "JSON file data provider for reading standard JSON files",
            "type": "JsonFileReadDataProvider",
            "supports_read": True,
            "supports_request": False,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "File path",
                "short_desc": "The path to the JSON file to read",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The filesystem path or location URL of the JSON file to read; mutually exclusive "
                    "with `stream` and `data`; resolved with a call to "
                    "[FileLocationHandler::getBinaryStreamFromLocation()]("
                    "https://qoretechnologies.com/manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a29c2338efc901a6b8f24542505e2a094)",
                "example_value": "/tmp/data.json",
                "exclusive_with": ("stream", "data"),
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Input stream",
                "short_desc": "The input stream to read from",
                "type": AbstractDataProviderType::get(new Type("InputStream")),
                "desc": "An input stream to read JSON data from; mutually exclusive with `path` and `data`",
                "exclusive_with": ("path", "data"),
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "Data",
                "short_desc": "JSON data as a string",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "JSON data provided directly as a string; mutually exclusive with `path` and `stream`",
                "example_value": "[{\"name\": \"Alice\", \"age\": 30}]",
                "exclusive_with": ("path", "stream"),
            },
            "encoding": <DataProviderOptionInfo>{
                "display_name": "Encoding",
                "short_desc": "Character encoding for the input",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The character encoding to use when reading the input (default: `UTF-8`)",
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
            "encoding_errors": EncodingErrorsOptionInfo,
        };
    }

    private {
        #! The file path, if any
        *string path;

        #! The input stream, if any
        *Qore::InputStream stream;

        #! The inline data, if any
        *string data;

        #! The encoding
        string encoding;

        #! What text read that is not valid in its encoding gives; see @ref encoding_errors
        string encoding_errors;
    }

    private:internal {
        #! The URL parse mode of the code that created or deserialized the provider
        /** Each search reads @ref path in at least this mode; it is not serialized, and a derived class cannot set it
        */
        transient UrlParseMode creator_url_mode = get_url_parse_mode();

        # the objects that count what is read for a limit, by thread
        transient hash<string, object> counting = {};

        #! The permission to replace the references in the path, if the provider was created with a grant
        transient *EnvReferenceProof env_proof;
    }

    #! Creates the provider from constructor options
    /** @param options provider options as a generic hash; one of <tt>path</tt>, <tt>stream</tt>, or <tt>data</tt> must be provided

        @throw JSON-FILE-READ-ERROR if no input source is provided or conflicting options are given

        @note With \c path, each search reads the location in the stricter of the
        @ref url_parse_modes "URL parse mode" of the code that creates the provider and the mode of the code that
        searches it (see @ref Qore::call_with_url_parse_mode_floor() "call_with_url_parse_mode_floor()"); a
        deserialized provider has the mode of the code that deserialized it in place of that of its creator
    */
    constructor(*hash<auto> options) {
        *hash<auto> copts = checkOptions("JSON-FILE-READ-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream || copts.data) {
                error("JSON-FILE-READ-ERROR", "option `path` is mutually exclusive with `stream` and `data`");
            }
            # the code that creates the object may hand on the permission to replace the references in the location
            env_proof = EnvReferenceProof::takeGranted(copts.path);
            # a reference to an environment variable is refused for the code that creates the object
            if (!env_proof) {
                FileLocationHandler::checkEnvironmentReferences(copts.path);
            }
            path = copts.path;
        } else if (copts.stream) {
            if (copts.data) {
                error("JSON-FILE-READ-ERROR", "option `stream` is mutually exclusive with `data`");
            }
            stream = copts.stream;
        } else if (copts.data) {
            data = copts.data;
        } else {
            throw "JSON-FILE-READ-ERROR", "one of `path`, `stream`, or `data` must be provided";
        }
        encoding = copts.encoding ?? DefaultEncoding;
        encoding_errors = copts.encoding_errors ?? ENCODING_ERRORS_RAISE;
    }

    #! Returns the data provider name
    string getName() {
        # the location is given with any password masked (qore#9022)
        return path ? get_masked_url(path) : "jsonread";
    }

    #! Returns the data provider description
    *string getDesc() {
        if (path) {
            # the location is given with any password masked (qore#9022)
            return sprintf("JSON file data provider for file: %s", get_masked_url(path));
        }
        return "JSON file data provider";
    }

    #! Returns an iterator for the records
    /** @param where_cond the search criteria
        @param search_options the search options

        @return an iterator for the JSON records
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # with a limit, counts the data until the iterator with the records ends
        *object kept = keep_limited ? countKeptData("json-file-read") : NOTHING;
        string json_str = kept ? readCountedContent(kept) : readContent();
        auto parsed = parse_json(json_str);
        list<hash<auto>> records;
        if (parsed.typeCode() == NT_LIST) {
            records = map ($1.typeCode() == NT_HASH ? $1 : {"value": $1}), parsed;
        } else if (parsed.typeCode() == NT_HASH) {
            records = (parsed,);
        } else {
            records = ({"value": parsed},);
        }
        return kept
            ? new JsonFileRecordIterator(kept, new ListIterator(records), where_cond, search_options)
            : new DefaultRecordIterator(new ListIterator(records), where_cond, search_options);
    }

    #! Returns an open record type because JSON object fields are data-dependent
    /** JSON input can contain arbitrary object fields, and constructor options
        can be resolved only when an integration executes. Advertising an open
        record type allows callers such as data pipelines to accept the record
        stream without parsing input early or inventing a static schema.

        @param search_options ignored search options
        @return @ref NOTHING to represent an open record shape
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(
            *hash<auto> search_options) {
        return NOTHING;
    }

    # calls readContent() with the object that counts for this call; it has no argument for it, as a derived class can
    # have a method of its own
    private:internal string readCountedContent(object kept) {
        string tid = gettid().toString();
        # code of the stream can start another search
        *object old = counting{tid};
        counting{tid} = kept;
        on_exit {
            if (old) {
                counting{tid} = old;
            } else {
                remove counting{tid};
            }
        }
        string rv = readContent();
        if (kept.empty()) {
            # inline data, or a method of a derived class has read the data
            kept.add(rv.size());
        }
        return rv;
    }

    #! Reads all content from the configured input source
    /** @return the JSON string content

        @throw JSON-FILE-READ-ERROR if the input source cannot be read
    */
    private string readContent() {
        string content = readContentIntern();
        # JSON is parsed as UTF-8; text in a UTF-16 or UTF-32 encoding is converted
        return content.encoding() =~ /^UTF-(16|32)/ ? convert_encoding(content, "UTF-8") : content;
    }

    #! Reads the content in its encoding
    private string readContentIntern() {
        *object kept = keep_limited ? counting{gettid().toString()} : NOTHING;
        if (exists data) {
            # readCountedContent() counts it
            return data;
        }
        Qore::InputStream is;
        if (exists stream) {
            is = stream;
        } else {
            # the location is read as the creator reads it, or in the stricter mode of the code that searches
            code get_stream = Qore::InputStream sub (string location) {
                return call_with_url_parse_mode_floor(creator_url_mode, Qore::InputStream sub () {
                    return FileLocationHandler::getBinaryStreamFromLocation(location);
                });
            };
            is = env_proof ? env_proof.readWith(path, get_stream) : get_stream(path);
        }
        if (kept) {
            is = new BinaryInputStream(kept.readAll(is));
        }
        StreamReader reader(is, encoding, encoding_errors);
        *string content = reader.readString(-1);
        if (!exists content) {
            throw "JSON-FILE-READ-ERROR", "empty input from stream";
        }
        return content;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
