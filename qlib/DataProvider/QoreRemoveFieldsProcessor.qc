# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreRemoveFieldsProcessor class definition

/** QoreRemoveFieldsProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that removes specified fields from records
public class QoreRemoveFieldsProcessor inherits AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "QoreRemoveFieldsProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_TRANSFORM,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Fields to remove",
                "short_desc": "Field names to remove",
                "desc": "A list of field names to remove from each record; supports dot-notation for nested "
                    "fields (e.g. `address.city`)",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
        };
    }

    private {
        #! List of field names to remove
        list<string> field_list;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (copts.fields.val()) {
            field_list = AbstractDataProvider::parseFieldList(
                AbstractDataProvider::getFieldListOption(options, copts, "fields"));
            if (!field_list) {
                throw "CONSTRUCTOR-ERROR", "no valid field names found in 'fields' option";
            }
            AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "fields", field_list);
        }
    }

    #! Returns the name of this data provider
    string getName() {
        return "remove-fields";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Removes specified fields from each record; any fields not in the removal list are passed "
            "through unchanged";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Processes a single record and returns the result
    private *auto processRecordImpl(auto record) {
        if (!field_list) {
            throw "PROCESSOR-ERROR", "QoreRemoveFieldsProcessor: no field list configured; "
                "provide the 'fields' option";
        }
        if (canUseColumnShapes()) {
            # each field is a top-level key
            return record - field_list;
        }
        hash<auto> rv = record;
        foreach string field in (field_list) {
            rv = AbstractDataProvider::removeFieldValue(rv, field);
        }
        return rv;
    }

    #! Returns True if configured fields can be removed from a column block directly
    private bool canUseColumnShapes() {
        return all AbstractDataProvider::isPlainFieldPath($1), field_list;
    }

    #! Removes fields from a DataFrame by selecting the remaining columns
    private auto removeDataFrameFields(auto records) {
        hash<string, bool> remove_set = map {$1: True}, field_list;
        list<string> keep_fields;
        foreach string name in (records.columnNames()) {
            if (!remove_set{name}) {
                push keep_fields, name;
            }
        }
        return records.select(keep_fields);
    }

    #! Processes an explicitly-shaped block without row materialization when possible
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        if (!field_list) {
            throw "PROCESSOR-ERROR", "QoreRemoveFieldsProcessor: no field list configured; "
                "provide the 'fields' option";
        }
        if (!canUseColumnShapes()) {
            list<auto> rows = shape == DataProviderShape::RowRecords
                ? (records,) : AbstractDataProcessor::convertShape(records, shape, DataProviderShape::RowRecords);
            *list<auto> selected = processRecordsImpl(rows);
            if (!selected) {
                return;
            }
            switch (shape) {
                case DataProviderShape::RowRecords:
                    return selected.size() == 1 ? selected[0] : selected;
                case DataProviderShape::HashOfLists:
                    # the records may have different fields; every column has one value for each record
                    return AbstractDataProcessor::alignedRecordsToHashList(selected);
                case DataProviderShape::DataFrameBlock:
                    return AbstractDataProcessor::getDataFrameClass().newObject(selected);
                case DataProviderShape::BufferColumns:
                    return ColumnarResult::fromRows(selected);
            }
        }

        switch (shape) {
            case DataProviderShape::RowRecords:
                return processRecordImpl(records);
            case DataProviderShape::DataFrameBlock:
                return removeDataFrameFields(records);
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(records)) {
                    # the remaining columns keep their schema (qore#6219)
                    hash<auto> columns = records.toColumnHash() - field_list;
                    return AbstractDataProcessor::columnarResultWithSchemas(records, columns,
                        (map {$1: $1}, keys columns) ?? {});
                }
                return records - field_list;
            case DataProviderShape::HashOfLists:
                return records - field_list;
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s cannot process unsupported data shape %s",
            self.className(), AbstractDataProcessor::shapeName(shape));
    }

    #! Processes hash-of-lists blocks without row materialization when possible
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        return processRecordsShapeImpl(records, DataProviderShape::HashOfLists);
    }

    #! Computes the output type based on the input type and the configured field removal list
    /** @param input_type the output type from the preceding pipeline state

        @return a HashDataType with the specified fields removed from the input type,
        or NOTHING if the input type has no fields or the processor is not configured

        @since %DataProvider 3.4
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeWithInputTypeImpl(
            *AbstractDataProviderType input_type) {
        if (!field_list || !input_type) {
            return;
        }
        *hash<string, AbstractDataField> input_fields = input_type.getFields();
        if (!input_fields) {
            return;
        }
        # remove the specified fields
        hash<string, AbstractDataField> fields = input_fields;
        foreach string field in (field_list) {
            # a plain path is the one key it is written as (also the empty key, as getFieldValue() reads it)
            list<string> path = AbstractDataProvider::isPlainFieldPath(field)
                ? (field,)
                : AbstractDataProvider::getFieldPath(field);
            fields = QoreRemoveFieldsProcessor::removeTypeField(fields, path, 0);
        }
        HashDataType rv(input_type.getName() + " (filtered)");
        foreach AbstractDataField field in (fields.iterator()) {
            rv.addField(field);
        }
        return rv.getFields() ? rv : NOTHING;
    }

    #! Returns type fields without the field at a field path
    /** A field of a nested hash type is removed from a copy of that type; when the type on the path cannot be
        copied (it is not a hash type with fields of a Qore field), the field is kept

        @param fields the fields
        @param path the keys of the field path
        @param i the index of the key in \a path to look up in \a fields

        @return the fields without the field at the path; the fields and types passed are not changed
    */
    private static hash<string, AbstractDataField> removeTypeField(hash<string, AbstractDataField> fields,
            list<string> path, int i) {
        string key = path[i];
        if (!fields{key}) {
            return fields;
        }
        if (i == path.size() - 1) {
            return fields - key;
        }
        AbstractDataField field = fields{key};
        AbstractDataProviderType type = field.getType();
        *hash<string, AbstractDataField> child_fields = type.getFields();
        if (!child_fields || !(type instanceof HashDataType) || !(field instanceof QoreDataField)) {
            return fields;
        }
        QoreDataField new_field = cast<QoreDataField>(field).copy();
        new_field.updateFieldType(cast<HashDataType>(type).copyWithFields(
            QoreRemoveFieldsProcessor::removeTypeField(child_fields, path, i + 1)));
        fields{key} = new_field;
        return fields;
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
