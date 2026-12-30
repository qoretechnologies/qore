# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file EdifactReadDataProvider.qc EDIFACT read data provider

/*  EdifactReadDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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


#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! EDIFACT read data provider
    /** Each search reads the file or data from the beginning. An input stream, and a path that is not a regular file,
        such as a named pipe, support one search; a second search raises EDIFACT-READ-ERROR.

        The constructor opens a file, so that it raises the errors of the location, but reads no data; errors in the
        data are raised by the search.

        The text is kept in memory until the iterator of the search ends; an object given with
        @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()" can limit it.
    */
    public class EdifactReadDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            #! Constructor options
            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File location",
                    "short_desc": "The location of the EDIFACT file to read",
                    "type": AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromLocation: True,
                    }),
                    "desc": "The absolute or relative path to the EDIFACT file. Supports standard file "
                        "location syntax including file://, sftp://, etc.",
                    "required": True,
                },
                "data": <DataProviderOptionInfo>{
                    "display_name": "EDIFACT data",
                    "short_desc": "EDIFACT message data as a string",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The raw EDIFACT message data as a string. Use this option instead of 'path' "
                        "when the data is already in memory.",
                },
                "stream": <DataProviderOptionInfo>{
                    "display_name": "Input stream",
                    "short_desc": "Input stream containing EDIFACT data",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "An InputStream object to read EDIFACT data from. Use this option for "
                        "streaming large files or network sources.",
                },
                "encoding": <DataProviderOptionInfo>{
                    "display_name": "Character encoding",
                    "short_desc": "Character encoding of the EDIFACT data",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The character encoding used in the EDIFACT message. Common values are "
                        "ISO-8859-1 (Latin-1, default for UNOC) and UTF-8 (for UNOY).",
                    "default_value": EdifactEncoding::ISO_8859_1,
                    "allowed_values": AllowedEncodings,
                },
                "encoding_errors": EncodingErrorsOptionInfo,
                "skip_service_segments": <DataProviderOptionInfo>{
                    "display_name": "Skip service segments",
                    "short_desc": "Skip envelope segments during iteration",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "If `True`, skip service segments (`UNA`, `UNB`, `UNZ`, `UNH`, `UNT`, `UNG`, `UNE`, `UNS`) "
                        "during iteration, returning only business data segments.",
                    "default_value": False,
                },
            };

            #! Provider info
            const ProviderInfo = <DataProviderInfo>{
                "name": "edifactread",
                "desc": "EDIFACT read data provider",
                "type": "EdifactReadDataProvider",
                "supports_read": True,
                "supports_search_expressions": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            # opens the location
            *code open_input;

            # the stream, or the stream opened on a path that can be read only once, until it is searched
            *Qore::InputStream stream;

            *string data;

            # the options of the iterators
            *hash<auto> iterator_opts;
        }

        #! Creates the data provider
        constructor(string path, *hash<auto> opts) {
            setPath(path, opts);
        }

        #! Creates the data provider from a hash
        constructor(*hash<auto> opts) {
            if (opts.path) {
                setPath(opts.path, opts);
                return;
            }
            iterator_opts = opts;
            if (opts.data) {
                data = opts.data;
            } else if (opts.stream) {
                stream = opts.stream;
            } else {
                throw "EDIFACT-READ-ERROR", "one of 'path', 'data', or 'stream' must be provided";
            }
        }

        private setPath(string path, *hash<auto> opts) {
            @assert(path.val(), "file path cannot be empty");
            iterator_opts = opts;
            UrlParseMode creator_url_mode = get_url_parse_mode();
            code open = Qore::InputStream sub () {
                return call_with_url_parse_mode_floor(creator_url_mode, Qore::InputStream sub () {
                    return EdifactFileIterator::openInput(path);
                });
            };
            # errors of the location are raised at construction
            Qore::InputStream is = open();
            bool read_once = call_with_url_parse_mode_floor(creator_url_mode, bool sub () {
                return EdifactFileIterator::isReadOnce(path);
            });
            if (read_once) {
                # opening a pipe again would wait for another writer and lose what was written to this stream
                stream = is;
            } else {
                open_input = open;
            }
        }

        private synchronized Qore::InputStream takeStream() {
            if (!stream) {
                throw "EDIFACT-READ-ERROR", "an EDIFACT input stream, or a path that is not a regular file, can "
                    "be searched only once";
            }
            return remove stream;
        }

        #! Returns the data provider name
        string getName() {
            return "edifactread";
        }

        #! Returns the data provider info
        hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        #! Returns an iterator for the data
        AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
            # with a limit, counts the text until the iterator with the segments ends
            *object kept = keep_limited ? countKeptData("edifact-read") : NOTHING;
            return new EdifactReadDataProviderRecordIterator(getIterator(kept), kept);
        }

        # asks the limit, if there is one, for the text before it is kept
        private:internal EdifactAbstractIterator getIterator(*object kept) {
            if (exists data) {
                if (kept) {
                    kept.add(data.size());
                }
                return new EdifactDataIterator(data, iterator_opts);
            }
            Qore::InputStream is = open_input ? open_input() : takeStream();
            if (kept) {
                is = new BinaryInputStream(kept.readAll(is));
            }
            return new EdifactIterator(is, iterator_opts);
        }
    }

    #! Record iterator for EDIFACT read data provider
    class EdifactReadDataProviderRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator<hash<auto>> {
        private {
            EdifactAbstractIterator m_iterator;
        }

        private:internal {
            # counts the text for a limit as long as the segments are kept; a copy has the same object
            transient *object kept;
        }

        constructor(EdifactAbstractIterator iterator, *object kept) {
            m_iterator = iterator;
            self.kept = kept;
        }

        bool valid() {
            return m_iterator.valid();
        }

        bool nextImpl() {
            return m_iterator.next();
        }

        hash<auto> getValue() {
            return m_iterator.getValue();
        }

        *hash<string, DataProvider::AbstractDataField> getRecordType() {
            # Return a generic record type for EDIFACT segments
            return {
                "tag": new DataProvider::QoreDataField("tag", "Segment tag", StringType),
                "data_elements": new DataProvider::QoreDataField("data_elements", "Segment elements", AutoListType),
                "raw": new DataProvider::QoreDataField("raw", "Raw segment string", StringType),
            };
        }
    }

    #! Factory for EDIFACT read data provider
    public class EdifactReadDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            #! Factory info
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "edifactread",
                "desc": "EDIFACT read data provider factory",
                "children_can_support_records": True,
            };
        }

        #! Returns the factory name
        string getName() {
            return "edifactread";
        }

        #! Returns the factory info
        hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        #! Returns the provider info
        hash<DataProviderInfo> getProviderInfoImpl() {
            return EdifactReadDataProvider::ProviderInfo;
        }

        #! Returns the class for the data provider
        Class getClassImpl() {
            return Class::forName("EdifactUtil::EdifactReadDataProvider");
        }
    }

}
