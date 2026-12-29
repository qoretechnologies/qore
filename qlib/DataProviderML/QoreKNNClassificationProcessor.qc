# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreKNNClassificationProcessor class definition

/** QoreKNNClassificationProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProviderML module
public namespace DataProviderML {
#! Pipeline processor that classifies records using K-Nearest Neighbors
/** Accumulates records in windows and uses the ML::KNN algorithm in classification
    mode to predict class labels for each record based on its nearest neighbors.

    A failed run can update an existing model. For exact replay, create a new processor or reload the model.
*/
public class QoreKNNClassificationProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreKNNClassificationProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Comparison fields",
                "short_desc": "Which numeric fields to use when finding similar records",
                "desc": "The numeric fields used to determine which records are most similar. "
                    "For example, to classify customers, select `age`, `income`, and "
                    "`spending_score` — the model finds the most similar past customers "
                    "to predict the category.\n\n"
                    "At least 1 field is required",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
            "target_field": <DataProviderOptionInfo>{
                "display_name": "Category field",
                "short_desc": "Which numeric field contains the category code",
                "desc": "The field that contains a **numeric** category code for each record. "
                    "For example, `risk_level` with values `0`, `1`, `2` or `segment_id` "
                    "with values `1`, `2`, `3`. The model looks at this field on the most "
                    "similar records and picks the most common value.\n\n"
                    "**Note**: categories must be numeric (integers); use a numeric code "
                    "for text categories (e.g., `0` = low, `1` = medium, `2` = high)",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Batch size",
                "short_desc": "How many example records to learn from",
                "desc": "How many labeled records to collect as the reference set. New "
                    "records are compared against these examples to find the most similar "
                    "ones. Must be larger than the number of neighbors.\n\n"
                    "**Tip**: use at least `50`\u2013`200` for reliable results",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 100,
            },
            "k": <DataProviderOptionInfo>{
                "display_name": "Number of neighbors",
                "short_desc": "How many similar records to look at",
                "desc": "How many of the most similar records to consult when making a "
                    "prediction. For example, `5` means \"look at the 5 most similar past "
                    "records and go with the majority.\"\n\n"
                    "**Tip**: start with `5`\u2013`10`; smaller values react more to "
                    "individual records, larger values give smoother predictions",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 5,
            },
            "metric": <DataProviderOptionInfo>{
                "display_name": "Similarity method",
                "short_desc": "How to measure how similar two records are",
                "desc": "How to calculate the similarity between records",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "euclidean",
                        "display_name": "Straight-line distance (default)",
                        "desc": "Measures the direct distance between two records' values. "
                            "Works well when all fields are on a similar scale (e.g., all in "
                            "dollars, all in years)",
                    },
                    <AllowedValueInfo>{
                        "value": "manhattan",
                        "display_name": "Block distance",
                        "desc": "Measures distance by adding up the differences in each "
                            "field separately. Less affected by a single field with a very "
                            "large difference",
                    },
                    <AllowedValueInfo>{
                        "value": "cosine",
                        "display_name": "Direction similarity",
                        "desc": "Measures whether records point in the same direction rather "
                            "than whether they have the same magnitude. Best for comparing "
                            "proportions or patterns rather than absolute values",
                    },
                ),
            },
            "weight_func": <DataProviderOptionInfo>{
                "display_name": "Neighbor influence",
                "short_desc": "Should closer neighbors count more?",
                "desc": "Whether all similar records count equally, or closer ones have "
                    "more say in the prediction",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "uniform",
                        "display_name": "Equal influence (default)",
                        "desc": "All neighbors get an equal vote regardless of how close "
                            "they are",
                    },
                    <AllowedValueInfo>{
                        "value": "distance",
                        "display_name": "Closer = more influence",
                        "desc": "Neighbors that are more similar to the new record have a "
                            "bigger say in the prediction — a very similar record counts "
                            "more than a somewhat similar one",
                    },
                ),
            },
        };
    }

    private {
        #! Configured feature field names
        list<string> fields;

        #! Target field name
        string target_field;

        #! Configured window size
        int window_size;

        #! Number of neighbors
        int k;

        #! Distance metric
        *string metric;

        #! Weight function
        *string weight_func;

        #! Retained KNN model instance
        *ML::KNN model;
        bool model_at_flush = False;

        #! Accumulated records
        list<hash<auto>> buffer;

        #! Whether configured
        bool configured = False;
    }

    private saveProcessorStateImpl() {
        model_at_flush = exists model;
    }

    private discardWindowImpl() {
        buffer = ();
        if (!model_at_flush) {
            remove model;
        }
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        checkFieldPathOptions(options, copts);
        fields = DataProvider::AbstractDataProvider::parseFieldList(
            DataProvider::AbstractDataProvider::getFieldListOption(options, copts, "fields"));
        if (!fields) {
            throw "CONSTRUCTOR-ERROR", "no valid field names provided in 'fields' option";
        }
        target_field = copts.target_field;
        if (!target_field.val()) {
            throw "CONSTRUCTOR-ERROR", "target_field option is required";
        }
        window_size = copts.window_size;
        if (window_size < 2) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size must be >= 2; got %d", window_size);
        }
        k = copts.k;
        if (k < 1) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("k must be >= 1; got %d", k);
        }
        if (window_size < k) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size (%d) must be >= k (%d); KNN requires at least "
                    "as many data points as neighbors", window_size, k);
        }
        metric = copts.metric;
        weight_func = copts.weight_func;
        buffer = ();
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "knn-classification";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Classifies records by finding the most similar records in the training "
            "data and using majority voting; accumulates records in windows, fits a model, "
            "and emits predicted category labels with confidence scores";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accumulates records; emits predictions when window is full
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreKNNClassificationProcessor: not configured; provide constructor options";
        }
        push buffer, record;
        if (buffer.lsize() >= window_size) {
            list<auto> results = processWindow(buffer);
            buffer = ();
            return results;
        }
        return;
    }

    #! Flushes remaining buffered data
    private *list<auto> flushRecordsImpl() {
        if (!configured || !buffer) {
            return;
        }
        if (buffer.lsize() >= k) {
            list<auto> results = processWindow(buffer);
            buffer = ();
            return results;
        }
        buffer = ();
        return;
    }

    #! Processes a window of records through KNN classification
    private list<auto> processWindow(list<hash<auto>> records) {
        # extract feature matrix and target vector
        list<list<float>> matrix;
        list<float> targets;
        foreach hash<auto> rec in (records) {
            list<float> row;
            foreach string f in (fields) {
                push row, DataProvider::AbstractDataProvider::getFieldValue(rec, f).toFloat();
            }
            push matrix, row;
            push targets, DataProvider::AbstractDataProvider::getFieldValue(rec, target_field).toFloat();
        }

        # create options hash for the model
        hash<auto> model_opts = {
            "k": k,
            "task": "classification",
        };
        if (exists metric) {
            model_opts.metric = metric;
        }
        if (exists weight_func) {
            model_opts.weight_func = weight_func;
        }

        # fit the model on the first window or if no model exists
        if (!model) {
            model = new ML::KNN(model_opts);
            model.fitMatrix(matrix, targets);
        } else {
            # predict with existing model
        }

        # predict all records
        list<hash<ML::KNNClassificationResult>> predictions = model.predictClassificationMatrix(matrix);

        # emit one event per record
        list<auto> events;
        for (int i = 0; i < records.lsize(); ++i) {
            hash<auto> record_values;
            foreach string f in (fields) {
                record_values{AbstractDataProviderMLProcessor::getDerivedFieldName(f)} =
                    DataProvider::AbstractDataProvider::getFieldValue(records[i], f);
            }
            record_values{AbstractDataProviderMLProcessor::getDerivedFieldName(target_field)} =
                DataProvider::AbstractDataProvider::getFieldValue(records[i], target_field);
            push events, <KNNClassificationEventInfo>{
                "event_type": "knn-classification",
                "predicted_class": predictions[i].predicted_class,
                "confidence": predictions[i].confidence,
                "record_values": record_values,
            };
        }
        return events;
    }

    #! Processes complete shaped windows through KNN classification
    private *hash<auto> processCompleteShapeWindows(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreKNNClassificationProcessor: not configured; provide constructor options";
        }

        list<string> value_fields;
        foreach string field in (fields) {
            push value_fields, field;
        }
        push value_fields, target_field;
        if (buffer || AbstractDataProviderMLProcessor::hasNestedFieldPath(value_fields)) {
            return;
        }

        int count = DataProvider::AbstractDataProcessor::shapeRecordCount(records, shape);
        if (!count) {
            return {"results": ()};
        }

        hash<auto> field_values = AbstractDataProviderMLProcessor::getShapeFieldValueLists(
            records, shape, value_fields, count);
        list<auto> events;
        int offset = 0;
        while (offset + window_size <= count) {
            events += processMatrixWindow(field_values, value_fields, offset, window_size);
            offset += window_size;
        }

        if (offset < count) {
            buffer = AbstractDataProviderMLProcessor::materializeShapeRows(records, shape, offset, count - offset);
        }
        return {"results": events};
    }

    #! Processes one matrix window through KNN classification
    private list<auto> processMatrixWindow(hash<auto> field_values, list<string> value_fields,
            int offset, int count) {
        list<list<float>> matrix = AbstractDataProviderMLProcessor::fieldValueListsToMatrix(
            field_values, fields, offset, count);
        list<float> targets;
        for (int row = offset; row < offset + count; ++row) {
            push targets, field_values{target_field}[row].toFloat();
        }

        hash<auto> model_opts = {
            "k": k,
            "task": "classification",
        };
        if (exists metric) {
            model_opts.metric = metric;
        }
        if (exists weight_func) {
            model_opts.weight_func = weight_func;
        }

        if (!model) {
            model = new ML::KNN(model_opts);
            model.fitMatrix(matrix, targets);
        }

        list<hash<ML::KNNClassificationResult>> predictions = model.predictClassificationMatrix(matrix);

        list<auto> events;
        for (int i = 0; i < count; ++i) {
            int row = offset + i;
            push events, <KNNClassificationEventInfo>{
                "event_type": "knn-classification",
                "predicted_class": predictions[i].predicted_class,
                "confidence": predictions[i].confidence,
                "record_values": AbstractDataProviderMLProcessor::recordValuesFromFieldValueLists(
                    field_values, value_fields, row),
            };
        }
        return events;
    }

    #! Uses the row-oriented implementation as a semantics-preserving fallback
    private *auto processShapeRowsFallback(auto records, DataProvider::DataProviderShape shape) {
        list<auto> rows = DataProvider::AbstractDataProcessor::convertShape(
            records, shape, DataProvider::DataProviderShape::RowRecords);
        *list<auto> results;
        foreach auto row in (rows) {
            *auto row_result = processRecordImpl(row);
            if (exists row_result) {
                if (row_result.typeCode() == NT_LIST) {
                    results += row_result;
                } else {
                    push results, row_result;
                }
            }
        }
        return AbstractDataProviderMLProcessor::convertRecordListOutputShape(results, shape);
    }

    #! Processes records in bulk hash-of-lists format
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        *auto result = processRecordsShapeImpl(records, DataProvider::DataProviderShape::HashOfLists);
        if (!exists result) {
            return;
        }
        return cast<hash>(result);
    }

    #! Processes shaped records without first materializing row hashes when possible
    private *auto processRecordsShapeImpl(auto records, DataProvider::DataProviderShape shape) {
        updatePendingOutputShape(shape);
        if (shape == DataProvider::DataProviderShape::RowRecords) {
            return processRecordImpl(records);
        }

        *hash<auto> native_result = processCompleteShapeWindows(records, shape);
        if (exists native_result) {
            return AbstractDataProviderMLProcessor::convertRecordListOutputShape(native_result.results, shape);
        }
        return processShapeRowsFallback(records, shape);
    }

    #! Supports shaped bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_AGGREGATE;
    }

    #! Returns the output type
    private *DataProvider::AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return new HashDeclDataType(TypedHash::forName("DataProviderML::KNNClassificationEventInfo"));
    }
}
}
