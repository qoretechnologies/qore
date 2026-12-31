# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Hl7v2DataProviders.qc HL7 v2 DataProvider integration

/*  Hl7v2DataProviders.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Hl7v2Util module namespace
public namespace Hl7v2Util {
    #! HL7 v2 read data provider
    /** Each search reads the file or data from the beginning.  A path that is not a regular file, such as a named pipe,
        supports one search; a second search raises HL7V2-READ-ERROR.

        The constructor opens a file, so that it raises the errors of the path, but reads no data; errors in the data
        are raised by the search.

        The text is kept in memory until the iterator of the search ends; an object given with
        @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()" can limit it.
    */
    public class Hl7v2ReadDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            const ResponseType = Hl7v2SegmentDataType;

            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File path",
                    "short_desc": "Path to the HL7 v2 message file",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Path to a file containing one HL7 v2 message.",
                },
                "data": <DataProviderOptionInfo>{
                    "display_name": "HL7 v2 data",
                    "short_desc": "HL7 v2 message data as a string",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Inline HL7 v2 message data. Use this option when the message is already in memory.",
                },
                "encoding_errors": EncodingErrorsOptionInfo,
            };

            const ProviderInfo = <DataProviderInfo>{
                "name": "hl7v2read",
                "desc": "HL7 v2 read data provider",
                "type": "Hl7v2ReadDataProvider",
                "supports_read": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            #! The absolute path of the file
            *string path;

            #! What text that is not valid in its encoding gives
            *string encoding_errors;

            #! Inline data
            *string data;
        }

        private:internal {
            # the path is not a regular file, such as a named pipe: its data can be read only once.  Not kept with a
            # serialized provider, as the one made from it has not opened the path
            transient *bool read_once;

            # the stream that the constructor opened on such a path, until it is searched
            transient *Qore::InputStream stream;
        }

        #! Creates the read provider from options
        constructor(*hash<auto> opts) {
            # a plain copy without a hashdecl, as reading a member that a typed hash does not declare raises an
            # exception (qore#10260)
            hash<auto> h += opts;
            if (h.data) {
                data = h.data;
            } else if (h.path) {
                # the path is the creator's input (qore#7806)
                check_creator_file_access("the 'path' option of the HL7 v2 read data provider");
                path = absolute_path(h.path) ? h.path : getcwd2() + DirSep + h.path;
                encoding_errors = h.encoding_errors;
                # errors of the path and of the option are raised at construction
                Qore::InputStream is = new FileInputStream(path);
                getReader(is);
                *string type = hstat(path).type;
                if (exists type && type != "REGULAR" && type != "DIRECTORY") {
                    # opening a pipe again would wait for another writer and lose what was written to this stream
                    read_once = True;
                    stream = is;
                }
            } else {
                throw "HL7V2-READ-ERROR", "one of `path` or `data` must be provided";
            }
        }

        #! Returns the provider name
        string getName() {
            return "hl7v2read";
        }

        private hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        private *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
            return ResponseType.getFields();
        }

        private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond,
                *hash<auto> search_options) {
            return getIterator(where_cond, search_options);
        }

        private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<DataProviderExpression> where_cond,
                *hash<auto> search_options) {
            return getIterator(where_cond, search_options);
        }

        private:internal AbstractDataProviderRecordIterator getIterator(*hash<auto> where_cond,
                *hash<auto> search_options) {
            # with a limit, counts the text until the iterator with the segments ends
            *object kept = keep_limited ? countKeptData("hl7v2-read") : NOTHING;
            Hl7v2Base base();
            return new Hl7v2SegmentRecordIterator(base.parseMessage(readText(kept)).segments, where_cond,
                search_options, kept);
        }

        # returns the text; asks the limit, if there is one, before it is kept
        private:internal string readText(*object kept) {
            if (exists data) {
                if (kept) {
                    kept.add(data.size());
                }
                return data;
            }
            Qore::InputStream is = read_once ? takeStream() : new FileInputStream(path);
            if (kept) {
                is = new BinaryInputStream(kept.readAll(is));
            }
            return getReader(is).readString(-1) ?? "";
        }

        private:internal synchronized Qore::InputStream takeStream() {
            if (!stream) {
                throw "HL7V2-READ-ERROR", sprintf("%y is not a regular file and can be searched only once", path);
            }
            return remove stream;
        }

        private:internal StreamReader getReader(Qore::InputStream is) {
            # HL7 v2 files are often in ISO-8859-1: "latin1" reads such a file that is not valid UTF-8
            return new StreamReader(is, NOTHING, encoding_errors);
        }
    }

    #! HL7 v2 write data provider
    /** A record is a plain or a typed hash in one of the following forms:
        - \c message: a parsed message (@ref Hl7v2MessageInfo)
        - \c segments: a list of parsed segments (@ref Hl7v2Segment), optionally with \c delimiters
          (@ref Hl7v2DelimiterInfo); a parsed message can therefore also be given as the record itself
        - \c tag and \c fields: a single segment, such as a record of the @ref Hl7v2ReadDataProvider

        If a record has several of them, the first one in this order is written and the others are ignored; a record
        with none of them is refused.  The record type (@ref Hl7v2WriteRecordDataType) accepts the same records.

        A message is written with its own delimiters; the default delimiters are used for segments without delimiters
        and for a single segment.
        The delimiters of a message given as \c message belong in that message: \c delimiters beside \c message is
        ignored.

        @par Example
        @code{.py}
%requires Hl7v2Util

Hl7v2Message msg(text);
hash<auto> result = new Hl7v2WriteDataProvider({"path": "out.hl7"}).createRecord(msg.getMessage());
        @endcode
    */
    public class Hl7v2WriteDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            const RequestType = Hl7v2WriteRecordDataType;
            const ResponseType = Hl7v2WriteResultDataType;

            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File path",
                    "short_desc": "Path to the HL7 v2 output file",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Path to write the serialized HL7 v2 message.",
                    "required": True,
                },
            };

            const ProviderInfo = <DataProviderInfo>{
                "name": "hl7v2write",
                "desc": "HL7 v2 write data provider",
                "type": "Hl7v2WriteDataProvider",
                "supports_create": True,
                "has_record": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            string path;
        }

        private:internal {
            #! The absolute path of the output file
            /** A provider that was deserialized has none, and it is not used if a derived class has changed the path
            */
            transient *string output_path;

            #! The path that @ref output_path was made from
            transient *string prepared_path;
        }

        #! Creates the write provider from options
        constructor(*hash<auto> opts) {
            if (!opts.path) {
                throw "HL7V2-WRITE-ERROR", "`path` must be provided";
            }
            check_creator_file_access("the 'path' option of the HL7 v2 write data provider");
            path = opts.path;
            output_path = absolute_path(opts.path) ? opts.path : getcwd2() + DirSep + opts.path;
            prepared_path = path;
        }

        #! Returns the provider name
        string getName() {
            return "hl7v2write";
        }

        private hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        private *hash<string, DataProvider::AbstractDataField> getCreateRecordTypeImpl(*hash<auto> create_options) {
            return RequestType.getFields();
        }

        private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
            hash<Hl7v2WriteText> out = hl7v2_format_write_record(rec);
            # the path is the creator's input (qore#7806)
            check_creator_file_access("the 'path' option of the HL7 v2 write data provider");
            File f();
            f.open2(prepared_path == path ? output_path : path, O_CREAT | O_WRONLY | O_TRUNC);
            f.write(out.text);
            return {
                "path": path,
                "characters": out.text.length(),
                "segments": out.segments,
            };
        }
    }

    #! Segment record iterator
    class Hl7v2SegmentRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator {
        private {
            list<hash<Hl7v2Segment>> segments;
            *hash<auto> where_cond;
            *hash<auto> search_options;
            int index = -1;
        }

        private:internal {
            # counts the text for a limit as long as the segments are kept; a copy has the same object
            transient *object kept;
        }

        constructor(list<hash<Hl7v2Segment>> segments, *hash<auto> where_cond, *hash<auto> search_options,
                *object kept)
                : AbstractDataProviderRecordIterator(search_options.requires_result, search_options.max_records) {
            self.segments = segments;
            self.where_cond = where_cond;
            self.search_options = search_options;
            self.kept = kept;
        }

        bool valid() {
            return index >= 0 && index < segments.size();
        }

        hash<auto> getValue() {
            if (!valid()) {
                throw "INVALID-ITERATOR", "the HL7 v2 segment iterator is not valid";
            }
            return segments[index];
        }

        *hash<string, DataProvider::AbstractDataField> getRecordType() {
            return Hl7v2SegmentDataType.getFields();
        }

        private bool nextImpl() {
            while (++index < segments.size()) {
                if (!where_cond || matchGeneric(segments[index], where_cond)) {
                    return True;
                }
            }
            return False;
        }
    }

    #! Factory for HL7 v2 read data provider
    public class Hl7v2ReadDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "hl7v2read",
                "desc": "HL7 v2 read data provider factory",
                "children_can_support_records": True,
            };
        }

        string getName() {
            return "hl7v2read";
        }

        private hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        private hash<DataProviderInfo> getProviderInfoImpl() {
            return Hl7v2ReadDataProvider::ProviderInfo;
        }

        private Class getClassImpl() {
            return Class::forName("Hl7v2Util::Hl7v2ReadDataProvider");
        }
    }

    #! Factory for HL7 v2 write data provider
    public class Hl7v2WriteDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "hl7v2write",
                "desc": "HL7 v2 write data provider factory",
                "children_can_support_records": True,
            };
        }

        string getName() {
            return "hl7v2write";
        }

        private hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        private hash<DataProviderInfo> getProviderInfoImpl() {
            return Hl7v2WriteDataProvider::ProviderInfo;
        }

        private Class getClassImpl() {
            return Class::forName("Hl7v2Util::Hl7v2WriteDataProvider");
        }
    }
}
