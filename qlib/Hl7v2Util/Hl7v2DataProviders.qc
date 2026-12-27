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
            hash<Hl7v2MessageInfo> message;
        }

        #! Creates the read provider from options
        constructor(*hash<auto> opts) {
            string data;
            if (opts.data) {
                data = opts.data;
            } else if (opts.path) {
                # the path is the creator's input (qore#7806)
                check_creator_file_access("the 'path' option of the HL7 v2 read data provider");
                # HL7 v2 files are often in ISO-8859-1: "latin1" reads such a file that is not valid UTF-8
                data = File::readTextFile(opts.path, encoding_errors: opts.encoding_errors);
            } else {
                throw "HL7V2-READ-ERROR", "one of `path` or `data` must be provided";
            }
            Hl7v2Base base();
            message = base.parseMessage(data);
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
            return new Hl7v2SegmentRecordIterator(message.segments, where_cond, search_options);
        }

        private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<DataProviderExpression> where_cond,
                *hash<auto> search_options) {
            return new Hl7v2SegmentRecordIterator(message.segments, where_cond, search_options);
        }
    }

    #! HL7 v2 write data provider
    /** A record is a plain or a typed hash in one of the following forms:
        - \c message: a parsed message (@ref Hl7v2MessageInfo)
        - \c segments: a list of parsed segments (@ref Hl7v2Segment), optionally with \c delimiters
          (@ref Hl7v2DelimiterInfo); a parsed message can therefore also be given as the record itself
        - \c tag and \c fields: a single segment, such as a record of the @ref Hl7v2ReadDataProvider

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
            Hl7v2Base base();
            string text;
            int segments;
            # a plain copy without the hashdecl of the record, as reading a member that a typed hash does not declare
            # raises an exception (qore#10245)
            hash<auto> h += rec;
            if (exists h.message || exists h.segments) {
                hash<auto> msg = h.message ?? h;
                hash<Hl7v2MessageInfo> message = Hl7v2WriteDataProvider::getMessageInfo(msg);
                text = base.formatMessage(message);
                segments = message.segments.size();
            } else if (exists h.tag && exists h.fields) {
                text = base.formatSegment(h) + "\r";
                segments = 1;
            } else {
                throw "HL7V2-WRITE-ERROR", "record must contain `message`, `segments`, or `tag` and `fields`";
            }
            # the path is the creator's input (qore#7806)
            check_creator_file_access("the 'path' option of the HL7 v2 write data provider");
            File f();
            f.open2(prepared_path == path ? output_path : path, O_CREAT | O_WRONLY | O_TRUNC);
            f.write(text);
            return {
                "path": path,
                "characters": text.length(),
                "segments": segments,
            };
        }

        #! Returns the message to write from a typed or a plain hash with the segments and optionally the delimiters
        /** @param msg the message; without \c delimiters, the default delimiters are used

            @return the message with only the members of @ref Hl7v2MessageInfo

            @throw HL7V2-WRITE-ERROR the message has no segments
        */
        private:internal static hash<Hl7v2MessageInfo> getMessageInfo(hash<auto> msg) {
            # a plain copy: see createRecordImpl()
            hash<auto> h += msg;
            if (!exists h.segments) {
                throw "HL7V2-WRITE-ERROR", "`message` must contain `segments`";
            }
            hash<auto> info = h.delimiters ?? (new Hl7v2Delimiters()).getInfo();
            return <Hl7v2MessageInfo>{
                "delimiters": new hash<Hl7v2DelimiterInfo>(info),
                "segments": h.segments,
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

        constructor(list<hash<Hl7v2Segment>> segments, *hash<auto> where_cond, *hash<auto> search_options)
                : AbstractDataProviderRecordIterator(search_options.requires_result, search_options.max_records) {
            self.segments = segments;
            self.where_cond = where_cond;
            self.search_options = search_options;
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
