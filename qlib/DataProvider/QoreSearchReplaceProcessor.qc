# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreSearchReplaceProcessor class definition

/** QoreSearchReplaceProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Pipeline processor that performs search and replace on a string field in each record
public class QoreSearchReplaceProcessor inherits AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "QoreSearchReplaceProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_TRANSFORM,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "field": <DataProviderOptionInfo>{
                "display_name": "Field name",
                "short_desc": "Field to apply search and replace on",
                "desc": "The name of the record field to apply the search and replace operation on; "
                    "the field must contain a string value; "
                    "supports dot-notation for nested fields (e.g. `address.street`)",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "search": <DataProviderOptionInfo>{
                "display_name": "Search Pattern",
                "short_desc": "Text or regex pattern to search for",
                "desc": "The search string or regular expression pattern to find in the "
                    "field value; when regex mode is enabled, supports full Qore regular "
                    "expression syntax",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "example_value": "old_value",
            },
            "replace": <DataProviderOptionInfo>{
                "display_name": "Replacement String",
                "short_desc": "Replacement text",
                "desc": "The replacement string to substitute for matches",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "example_value": "new_value",
            },
            "is_regex": <DataProviderOptionInfo>{
                "display_name": "Use Regex",
                "short_desc": "Use regex matching instead of literal",
                "desc": "If `True`, the search pattern is treated as a regular expression; "
                    "if `False`, it is treated as a literal string",
                "type": AbstractDataProviderTypeMap."bool",
                "required": False,
                "default_value": False,
            },
            "regex_options": <DataProviderOptionInfo>{
                "display_name": "Regex Options",
                "short_desc": "Regular expression options for matching",
                "desc": "A list of regular expression option names to apply when performing "
                    "regex matching (e.g. `RE_Global`, `RE_Caseless`)",
                "type": AbstractDataProviderTypeMap."*list",
                "required": False,
                "element_allowed_values": RegularExpressionArgInfo[2].allowed_values,
            },
        };
    }

    private {
        #! Field name
        string field;

        #! Search pattern
        string search;

        #! Replacement string
        string replace_str;

        #! Regex flag
        bool is_regex;

        #! Regex options bitfield
        int regex_opts = 0;

        #! Flag indicating if the processor has been configured
        bool configured = False;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.field.val()) {
            field = copts.field;
            AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "field", field);
            search = copts.search;
            replace_str = copts.replace;
            is_regex = copts.is_regex ?? False;
            if (*list<auto> ropts = copts.regex_options) {
                regex_opts = foldl $1 | $2, (map RegexOpts{$1}, ropts);
            }
            configured = True;
        }
    }

    #! Returns the name of this data provider
    string getName() {
        return "search-replace";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Performs search and replace on a string field in each record; supports both literal "
            "string matching and regular expression patterns with configurable regex options";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Processes a single record and returns the result
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR", "QoreSearchReplaceProcessor: not configured; provide 'field', "
                "'search', and 'replace' options";
        }
        # if the field doesn't exist or is not a string, pass through unchanged
        auto field_val = AbstractDataProvider::getFieldValue(record, field);
        if (!exists field_val || field_val.typeCode() != NT_STRING) {
            return record;
        }
        # the field is written where it was read
        return AbstractDataProvider::setFieldValue(record, field, replaceStringValue(field_val));
    }

    #! Applies the configured replacement to one string value
    private string replaceStringOnlyValue(string val) {
        if (is_regex) {
            val = regex_subst(val, search, replace_str, regex_opts);
        } else {
            if (regex_opts & RE_Global) {
                val = replace(val, search, replace_str);
            } else {
                # replace first occurrence only
                int pos = val.find(search);
                if (pos >= 0) {
                    val = val.substr(0, pos) + replace_str + val.substr(pos + search.length());
                }
            }
        }
        return val;
    }

    #! Applies the configured replacement to one nullable string value
    private *string replaceNullableStringValue(*string field_val) {
        if (!exists field_val) {
            return NOTHING;
        }
        return replaceStringOnlyValue(field_val);
    }

    #! Applies the configured replacement to one scalar value
    private auto replaceStringValue(auto field_val) {
        if (!exists field_val || field_val.typeCode() != NT_STRING) {
            return field_val;
        }
        return replaceStringOnlyValue(field_val);
    }

    #! Applies configured replacement to a top-level column block field
    private hash<auto> replaceColumnBlock(hash<auto> records) {
        hash<auto> result = records + {};
        if (!records.hasKey(field)) {
            return result;
        }
        if (result{field}.typeCode() == NT_LIST) {
            result{field} = map replaceStringValue($1), result{field};
            return result;
        }
        if (result{field}.typeCode() == NT_BUFFER
                && (result{field}.fullType() == "buffer<string>"
                    || result{field}.fullType() == "buffer<*string>")) {
            if (result{field}.fullType() == "buffer<string>") {
                list<string> values = ();
                foreach string value in (result{field}) {
                    values += replaceStringOnlyValue(value);
                }
                result{field} = new buffer<string>(values);
            } else {
                list<*string> values = ();
                foreach *string value in (result{field}) {
                    values += replaceNullableStringValue(value);
                }
                result{field} = new buffer<*string>(values);
            }
        }
        return result;
    }

    #! Applies configured replacement to a top-level DataFrame column without copying other columns
    private auto replaceDataFrameColumn(auto records) {
        if (!records.columnNames().contains(field)) {
            return records;
        }
        return records.withColumn(field, map replaceStringValue($1), records.getColumn(field));
    }

    #! Processes an explicitly-shaped block without row materialization when possible
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR", "QoreSearchReplaceProcessor: not configured; provide 'field', "
                "'search', and 'replace' options";
        }
        if (!AbstractDataProvider::isPlainFieldPath(field)) {
            list<auto> rows = shape == DataProviderShape::RowRecords
                ? (records,) : AbstractDataProcessor::convertShape(records, shape, DataProviderShape::RowRecords);
            *list<auto> processed = processRecordsImpl(rows);
            if (!processed) {
                return;
            }
            switch (shape) {
                case DataProviderShape::RowRecords:
                    return processed.size() == 1 ? processed[0] : processed;
                case DataProviderShape::HashOfLists:
                    # the records may have different fields; every column has one value for each record
                    return AbstractDataProcessor::alignedRecordsToHashList(processed);
                case DataProviderShape::DataFrameBlock:
                    return AbstractDataProcessor::getDataFrameClass().newObject(processed);
                case DataProviderShape::BufferColumns:
                    return ColumnarResult::fromRows(processed);
            }
        }

        switch (shape) {
            case DataProviderShape::RowRecords:
                return processRecordImpl(records);
            case DataProviderShape::HashOfLists:
                return replaceColumnBlock(records);
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(records)) {
                    # the other columns keep their schema, and the replaced column too if it is a string column,
                    # whose values stay strings (qore#6219)
                    hash<auto> columns = replaceColumnBlock(records.toColumnHash());
                    hash<auto> sources = (map {$1: $1}, keys columns, $1 != field) ?? {};
                    *hash<auto> field_schema = (map $1, records.schemaV2(), $1.name == field)[0];
                    if (field_schema.kind == "string") {
                        sources{field} = field;
                    }
                    return AbstractDataProcessor::columnarResultWithSchemas(records, columns, sources);
                }
                return replaceColumnBlock(records);
            case DataProviderShape::DataFrameBlock:
                return replaceDataFrameColumn(records);
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s cannot process unsupported data shape %s",
            self.className(), AbstractDataProcessor::shapeName(shape));
    }

    #! Processes hash-of-lists blocks without row materialization when possible
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        return processRecordsShapeImpl(records, DataProviderShape::HashOfLists);
    }

    #! Returns the input type as the output type (search-replace does not change field structure)
    /** @param input_type the output type from the preceding pipeline state

        @return the input type unchanged, since search-replace only modifies field values, not structure

        @since %DataProvider 3.4
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeWithInputTypeImpl(
            *AbstractDataProviderType input_type) {
        return input_type;
    }

    #! Indicates that this processor supports the bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_TRANSFORM;
    }

    #! Returns supported input shapes
    private list<DataProviderShape> supportedInputShapesImpl() {
        return (DataProviderShape::DataFrameBlock, DataProviderShape::BufferColumns,
            DataProviderShape::HashOfLists, DataProviderShape::RowRecords);
    }

    #! Returns supported output shapes
    private list<DataProviderShape> supportedOutputShapesImpl() {
        return supportedInputShapesImpl();
    }
}
}
