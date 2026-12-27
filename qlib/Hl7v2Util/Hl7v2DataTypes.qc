# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Hl7v2DataTypes.qc HL7 v2 DataProvider data type metadata

/*  Hl7v2DataTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! DataProvider metadata for HL7 v2 delimiter settings
    public class Hl7v2DelimiterInfoDataType inherits HashDataType {
        private {
            const Fields = {
                "field_separator": {
                    "display_name": "Field separator",
                    "short_desc": "Character separating fields",
                    "desc": "The HL7 v2 field separator from `MSH-1`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "|",
                },
                "component_separator": {
                    "display_name": "Component separator",
                    "short_desc": "Character separating components",
                    "desc": "The HL7 v2 component separator from `MSH-2`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "^",
                },
                "repetition_separator": {
                    "display_name": "Repetition separator",
                    "short_desc": "Character separating repetitions",
                    "desc": "The HL7 v2 repetition separator from `MSH-2`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "~",
                },
                "escape_character": {
                    "display_name": "Escape character",
                    "short_desc": "Character introducing escape sequences",
                    "desc": "The HL7 v2 escape character from `MSH-2`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "\\",
                },
                "subcomponent_separator": {
                    "display_name": "Subcomponent separator",
                    "short_desc": "Character separating subcomponents",
                    "desc": "The HL7 v2 subcomponent separator from `MSH-2`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "&",
                },
            };
        }

        constructor() : HashDataType("Hl7v2DelimiterInfo") {
            addQoreFields(Fields);
        }
    }

    #! Singleton delimiter metadata data type
    public const Hl7v2DelimiterInfoDataType = new Hl7v2DelimiterInfoDataType();

    #! DataProvider metadata for one parsed HL7 v2 field
    public class Hl7v2FieldDataType inherits HashDataType {
        private {
            const Fields = {
                "raw": {
                    "display_name": "Raw field",
                    "short_desc": "Original field text",
                    "desc": "The original escaped HL7 v2 field text before component parsing.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "Doe^Jane",
                },
                "repetitions": {
                    "display_name": "Repetitions",
                    "short_desc": "Parsed repetitions and components",
                    "desc": "Parsed field values as `repetition -> component -> subcomponent` lists. "
                        "Leaf values are unescaped strings.",
                    "type": AbstractDataProviderTypeMap."list",
                },
            };
        }

        constructor() : HashDataType("Hl7v2Field") {
            addQoreFields(Fields);
        }
    }

    #! Singleton field metadata data type
    public const Hl7v2FieldDataType = new Hl7v2FieldDataType();

    #! DataProvider metadata for one parsed HL7 v2 segment record
    public class Hl7v2SegmentDataType inherits HashDataType {
        private {
            const Fields = {
                "tag": {
                    "display_name": "Segment tag",
                    "short_desc": "Three-character HL7 segment tag",
                    "desc": "The three-character HL7 v2 segment tag, for example `MSH`, `PID`, or `OBX`.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "PID",
                },
                "index": {
                    "display_name": "Segment index",
                    "short_desc": "One-based segment position",
                    "desc": "The one-based position of the segment in the message.",
                    "type": AbstractDataProviderTypeMap."int",
                },
                "fields": {
                    "display_name": "Fields",
                    "short_desc": "Parsed HL7 fields",
                    "desc": "Parsed fields for the segment. For `MSH`, `fields[0]` is `MSH-1` and "
                        "`fields[1]` is `MSH-2`; other segments start with field `1`.",
                    "type": new ListDataType(Hl7v2FieldDataType),
                },
                "raw": {
                    "display_name": "Raw segment",
                    "short_desc": "Original segment text",
                    "desc": "The original segment text without the trailing message segment separator.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "PID|1||12345^^^MRN^MR||Doe^Jane",
                },
            };
        }

        constructor() : HashDataType("Hl7v2Segment") {
            addQoreFields(Fields);
        }
    }

    #! Singleton segment metadata data type
    public const Hl7v2SegmentDataType = new Hl7v2SegmentDataType();

    #! DataProvider metadata for a parsed HL7 v2 message
    public class Hl7v2MessageDataType inherits HashDataType {
        private {
            const Fields = {
                "delimiters": {
                    "display_name": "Delimiters",
                    "short_desc": "Message delimiter settings",
                    "desc": "Delimiter settings parsed from the message `MSH` segment; a message without them is "
                        "written with the default delimiters.",
                    "type": Hl7v2DelimiterInfoDataType.getOrNothingType(),
                },
                "segments": {
                    "display_name": "Segments",
                    "short_desc": "Parsed message segments",
                    "desc": "Parsed message segments in source order.",
                    "type": new ListDataType(Hl7v2SegmentDataType),
                },
            };
        }

        constructor() : HashDataType("Hl7v2Message") {
            addQoreFields(Fields);
        }
    }

    #! Singleton message metadata data type
    public const Hl7v2MessageDataType = new Hl7v2MessageDataType();

    #! DataProvider metadata for records accepted by the write provider
    /** A record has one of three forms: \c message, or \c segments, or \c tag and \c fields.  All fields are therefore
        optional, and acceptsValue() checks the record as a whole, by the same rules as
        @ref Hl7v2WriteDataProvider::createRecord() "Hl7v2WriteDataProvider::createRecord()": of several forms the
        first one in this order counts, and a record with none of them is refused.
    */
    public class Hl7v2WriteRecordDataType inherits HashDataType {
        public {
            const Fields = {
                "message": {
                    "display_name": "Message",
                    "short_desc": "Parsed message to serialize",
                    "desc": "A parsed HL7 v2 message hash with `delimiters` and `segments` keys. Use this "
                        "when round-tripping a parsed message or preserving custom delimiters.",
                    "type": Hl7v2MessageDataType.getOrNothingType(),
                },
                "segments": {
                    "display_name": "Segments",
                    "short_desc": "Parsed segments to serialize",
                    "desc": "Parsed HL7 v2 segments to serialize, with `delimiters` if they are given and otherwise "
                        "with the default delimiters.",
                    "type": new ListDataType(Hl7v2SegmentDataType, True),
                },
                "delimiters": {
                    "display_name": "Delimiters",
                    "short_desc": "Delimiters for `segments`",
                    "desc": "Delimiter settings to serialize `segments` with. A parsed message can be given as the "
                        "record itself with `delimiters` and `segments`.",
                    "type": Hl7v2DelimiterInfoDataType.getOrNothingType(),
                },
                "tag": {
                    "display_name": "Segment tag",
                    "short_desc": "Single segment tag",
                    "desc": "The three-character HL7 v2 segment tag for a single segment record.",
                    "type": AbstractDataProviderTypeMap."*string",
                    "example_value": "PID",
                },
                "fields": {
                    "display_name": "Fields",
                    "short_desc": "Single segment fields",
                    "desc": "Field values for a single segment record. Each item may be a scalar value or "
                        "a nested component list.",
                    "type": AbstractDataProviderTypeMap."*list",
                },
            };
        }

        constructor() : HashDataType("Hl7v2WriteRecord") {
            addQoreFields(Fields);
        }

        #! Returns the record as a plain hash if the write provider can write it
        /** @param value the record, as a plain or a typed hash

            @return the record as a plain hash; its values are not changed

            @throw TYPE-VALUE-ERROR the value is not a hash, has none of the three forms, or cannot be written
            @throw MISSING-VALUE-ERROR there is no value, and the type is not optional
        */
        auto acceptsValue(auto value) {
            if (!exists value && !or_nothing_type) {
                throw "MISSING-VALUE-ERROR", sprintf("No input value provided for hash type %y with defined fields: "
                    "%y", getName(), keys fields);
            }
            if (value.typeCode() != NT_HASH) {
                return HashDataType::acceptsValue(value);
            }
            hash<auto> rv += value;
            try {
                # the text is made as in the write provider, so that both accept the same records (qore#10260)
                hl7v2_format_write_record(rv);
            } catch (hash<ExceptionInfo> ex) {
                # the calls and assignments depend only on the record here, so that a language error of a call or an
                # assignment also means that the record is refused
                string code = ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR"
                    ? "TYPE-VALUE-ERROR"
                    : AbstractDataProviderType::getValueErrorCode(ex.err);
                rethrow code, sprintf("Error in type %y: %s: %s", getName(), ex.err, ex.desc);
            }
            checkConstraints(rv);
            return rv;
        }
    }

    #! The text of a record of the write provider
    hashdecl Hl7v2WriteText {
        #! the serialized segments
        string text;
        #! the number of segments
        int segments;
    }

    #! Returns the text of a record for the write provider and the record type
    /** @param rec the record, as a plain or a typed hash; see @ref Hl7v2WriteDataProvider

        @return the text and the number of segments

        @throw HL7V2-WRITE-ERROR the record has none of the three forms, or a message without segments
    */
    hash<Hl7v2WriteText> sub hl7v2_format_write_record(hash<auto> rec) {
        Hl7v2Base base();
        # a plain copy without the hashdecl of the record, as reading a member that a typed hash does not declare raises
        # an exception (qore#10245)
        hash<auto> h += rec;
        if (exists h.message || exists h.segments) {
            hash<auto> msg = h.message ?? h;
            hash<Hl7v2MessageInfo> message = hl7v2_get_write_message(msg);
            return <Hl7v2WriteText>{
                "text": base.formatMessage(message),
                "segments": message.segments.size(),
            };
        }
        if (exists h.tag && exists h.fields) {
            return <Hl7v2WriteText>{
                "text": base.formatSegment(h) + "\r",
                "segments": 1,
            };
        }
        throw "HL7V2-WRITE-ERROR", "record must contain `message`, `segments`, or `tag` and `fields`";
    }

    #! Returns the message to write from a typed or a plain hash with the segments and optionally the delimiters
    /** @param msg the message; without \c delimiters, the default delimiters are used

        @return the message with only the members of @ref Hl7v2MessageInfo

        @throw HL7V2-WRITE-ERROR the message has no segments
    */
    hash<Hl7v2MessageInfo> sub hl7v2_get_write_message(hash<auto> msg) {
        # a plain copy: see hl7v2_format_write_record()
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

    #! Singleton write request metadata data type
    public const Hl7v2WriteRecordDataType = new Hl7v2WriteRecordDataType();

    #! DataProvider metadata for write action responses
    public class Hl7v2WriteResultDataType inherits HashDataType {
        private {
            const Fields = {
                "path": {
                    "display_name": "File path",
                    "short_desc": "Path written",
                    "desc": "The output file path that received the serialized HL7 v2 message.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "/tmp/out.hl7",
                },
                "characters": {
                    "display_name": "Characters written",
                    "short_desc": "Serialized character count",
                    "desc": "The number of characters written to the output file.",
                    "type": AbstractDataProviderTypeMap."int",
                },
                "segments": {
                    "display_name": "Segments written",
                    "short_desc": "Serialized segment count",
                    "desc": "The number of HL7 v2 segments serialized to the output file.",
                    "type": AbstractDataProviderTypeMap."int",
                },
            };
        }

        constructor() : HashDataType("Hl7v2WriteResult") {
            addQoreFields(Fields);
        }
    }

    #! Singleton write response metadata data type
    public const Hl7v2WriteResultDataType = new Hl7v2WriteResultDataType();

    #! DataProvider metadata for schema provider responses
    public class Hl7v2SchemaResultDataType inherits HashDataType {
        private {
            const Fields = {
                "version": {
                    "display_name": "Schema version",
                    "short_desc": "HL7 v2 schema version",
                    "desc": "The HL7 v2 version represented by the generated schema artifact.",
                    "type": AbstractDataProviderTypeMap."string",
                    "example_value": "2.5.1",
                },
                "meta": {
                    "display_name": "Metadata",
                    "short_desc": "Schema artifact metadata",
                    "desc": "Metadata about the generated schema source, generator, license, and notes.",
                    "type": AbstractDataProviderTypeMap."hash",
                },
                "counts": {
                    "display_name": "Counts",
                    "short_desc": "Schema object counts",
                    "desc": "Counts for schema objects such as segment and field definitions.",
                    "type": AbstractDataProviderTypeMap."hash",
                },
                "segment_tags": {
                    "display_name": "Segment tags",
                    "short_desc": "Defined segment tags",
                    "desc": "Sorted list of segment tags defined in the schema.",
                    "type": AbstractDataProviderTypeMap."list",
                },
                "summary_only": {
                    "display_name": "Summary only",
                    "short_desc": "Whether full schema data is omitted",
                    "desc": "If `True`, the response omits the full schema hash from `schema`.",
                    "type": AbstractDataProviderTypeMap."bool",
                },
                "schema": {
                    "display_name": "Schema",
                    "short_desc": "Full schema data",
                    "desc": "Full generated schema hash when `summary_only` is `False`.",
                    "type": AbstractDataProviderTypeMap."hash",
                },
            };
        }

        constructor() : HashDataType("Hl7v2SchemaResult") {
            addQoreFields(Fields);
        }
    }

    #! Singleton schema response metadata data type
    public const Hl7v2SchemaResultDataType = new Hl7v2SchemaResultDataType();
}
