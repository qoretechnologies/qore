# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreLogisticRegressionProcessor class definition

/** QoreLogisticRegressionProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that performs logistic regression classification on data windows
/** Accumulates records in windows and uses the ML::LogisticRegression algorithm to
    fit a model and predict class labels for each record.

    A failed run can update an existing model. For exact replay, create a new processor or reload the model.
*/
public class QoreLogisticRegressionProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreLogisticRegressionProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Fields to analyze",
                "short_desc": "Which numeric fields help decide the category",
                "desc": "The numeric fields the model uses to decide which category each "
                    "record belongs to. For example, if categorizing loan applications as "
                    "approved/denied, select fields like `income`, `credit_score`, and "
                    "`debt_ratio`.\n\n"
                    "At least 1 field is required",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
            "target_field": <DataProviderOptionInfo>{
                "display_name": "Category field",
                "short_desc": "Which numeric field contains the category code",
                "desc": "The field that contains a **numeric** category code for each record. "
                    "For example, `risk_level` with values `1`, `2`, `3` or `approved` "
                    "with values `0` (denied) and `1` (approved).\n\n"
                    "**Note**: categories must be numeric; use a numeric code for text "
                    "categories (e.g., `0` = denied, `1` = approved)",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Batch size",
                "short_desc": "How many records to learn from before predicting",
                "desc": "How many labeled records to collect before the model learns and "
                    "starts predicting. The model studies these examples to understand the "
                    "pattern between the input fields and the category.\n\n"
                    "**Tip**: use at least 20\u201330 records per input field — for example, "
                    "with 4 fields, use at least `80`\u2013`120` records",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 100,
            },
            "learning_rate": <DataProviderOptionInfo>{
                "display_name": "Learning speed",
                "short_desc": "How quickly the model adjusts to the data",
                "desc": "How big of a step the model takes when learning from each example. "
                    "Smaller values are safer but slower; larger values are faster but may "
                    "miss the best answer. Most users should leave this at the default.\n\n"
                    "Default: `0.01`",
                "type": AbstractDataProviderTypeMap."*float",
            },
            "max_iterations": <DataProviderOptionInfo>{
                "display_name": "Maximum learning passes",
                "short_desc": "How many times to review the data",
                "desc": "The maximum number of times the model reviews the data to improve "
                    "its understanding. More passes can improve accuracy but take longer. "
                    "The model stops early if it has already found a good enough answer.\n\n"
                    "Default: `1000`",
                "type": AbstractDataProviderTypeMap."*int",
            },
            "regularization": <DataProviderOptionInfo>{
                "display_name": "Overfitting prevention",
                "short_desc": "How strongly to prevent memorizing instead of learning",
                "desc": "Controls how much the model is discouraged from memorizing the "
                    "training data instead of learning general patterns. Higher values "
                    "produce simpler, more general models. Lower values allow the model "
                    "to fit the training data more closely.\n\n"
                    "Default: `0.01`",
                "type": AbstractDataProviderTypeMap."*float",
            },
            "penalty": <DataProviderOptionInfo>{
                "display_name": "Overfitting prevention method",
                "short_desc": "Whether to apply overfitting prevention",
                "desc": "Whether and how to prevent the model from memorizing the training "
                    "data. Enabled by default and recommended for most use cases",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "l2",
                        "display_name": "Enabled (recommended)",
                        "desc": "Prevents the model from relying too heavily on any single "
                            "field; recommended for most use cases",
                    },
                    <AllowedValueInfo>{
                        "value": "none",
                        "display_name": "Disabled",
                        "desc": "No overfitting prevention; use only when you have a very "
                            "large dataset relative to the number of fields",
                    },
                ),
            },
            "online": <DataProviderOptionInfo>{
                "display_name": "Incremental learning",
                "short_desc": "Continuously improve categorization with new data",
                "desc": "When enabled, the first batch of records creates the initial model "
                    "and each subsequent batch refines it, allowing the categorization to "
                    "improve as more labeled examples flow through the pipeline. For example, "
                    "a spam filter can learn from newly labeled emails over time.\n\n"
                    "When disabled, each batch trains a completely new model from scratch.\n\n"
                    "Default: `True` (enabled)",
                "type": AbstractDataProviderTypeMap."*bool",
            },
            "fit_intercept": <DataProviderOptionInfo>{
                "display_name": "Include baseline",
                "short_desc": "Include a baseline value in the model",
                "desc": "Whether to include a baseline constant. This should almost always "
                    "be enabled — it allows the model to account for the overall tendency "
                    "in the data (e.g., if most applications are approved, the baseline "
                    "captures that).\n\n"
                    "Default: enabled",
                "type": AbstractDataProviderTypeMap."*bool",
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

        #! Learning rate
        *float learning_rate;

        #! Max iterations
        *int max_iterations;

        #! Regularization strength
        *float regularization;

        #! Penalty type
        *string penalty;

        #! Fit intercept option
        *bool fit_intercept;

        #! Online learning mode
        bool online = True;

        #! Retained model instance
        *ML::LogisticRegression model;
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
        if (exists copts.online) {
            online = copts.online;
        }
        learning_rate = copts.learning_rate;
        max_iterations = copts.max_iterations;
        regularization = copts.regularization;
        penalty = copts.penalty;
        fit_intercept = copts.fit_intercept;
        buffer = ();
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "logistic-regression";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Performs logistic regression classification on data windows; accumulates "
            "records, fits a model, and emits predicted category labels with probability "
            "scores for each record";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accumulates records; emits predictions when window is full
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreLogisticRegressionProcessor: not configured; provide constructor options";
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
        if (buffer.lsize() >= 2) {
            list<auto> results = processWindow(buffer);
            buffer = ();
            return results;
        }
        buffer = ();
        return;
    }

    #! Processes a window of records through LogisticRegression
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
        hash<auto> model_opts;
        if (exists learning_rate) {
            model_opts.learning_rate = learning_rate;
        }
        if (exists max_iterations) {
            model_opts.max_iterations = max_iterations;
        }
        if (exists regularization) {
            model_opts.regularization = regularization;
        }
        if (exists penalty) {
            model_opts.penalty = penalty;
        }
        if (exists fit_intercept) {
            model_opts.fit_intercept = fit_intercept;
        }

        # fit or update the model
        if (!model) {
            model = new ML::LogisticRegression(model_opts);
            model.fitMatrix(matrix, targets);
        } else if (online) {
            float lr = learning_rate ?? 0.01;
            model.updateMatrix(matrix, targets, lr);
        } else {
            model = new ML::LogisticRegression(model_opts);
            model.fitMatrix(matrix, targets);
        }

        # predict all records
        list<hash<ML::LogisticRegressionResult>> predictions = model.predictMatrix(matrix);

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
            push events, <LogisticRegressionEventInfo>{
                "event_type": "logistic-regression",
                "predicted_class": predictions[i].predicted_class,
                "max_probability": predictions[i].max_probability,
                "probabilities": predictions[i].probabilities,
                "record_values": record_values,
            };
        }
        return events;
    }

    #! Processes complete shaped windows through LogisticRegression
    private *hash<auto> processCompleteShapeWindows(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreLogisticRegressionProcessor: not configured; provide constructor options";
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

    #! Processes one matrix window through LogisticRegression
    private list<auto> processMatrixWindow(hash<auto> field_values, list<string> value_fields,
            int offset, int count) {
        list<list<float>> matrix = AbstractDataProviderMLProcessor::fieldValueListsToMatrix(
            field_values, fields, offset, count);
        list<float> targets;
        for (int row = offset; row < offset + count; ++row) {
            push targets, field_values{target_field}[row].toFloat();
        }

        hash<auto> model_opts;
        if (exists learning_rate) {
            model_opts.learning_rate = learning_rate;
        }
        if (exists max_iterations) {
            model_opts.max_iterations = max_iterations;
        }
        if (exists regularization) {
            model_opts.regularization = regularization;
        }
        if (exists penalty) {
            model_opts.penalty = penalty;
        }
        if (exists fit_intercept) {
            model_opts.fit_intercept = fit_intercept;
        }

        if (!model) {
            model = new ML::LogisticRegression(model_opts);
            model.fitMatrix(matrix, targets);
        } else if (online) {
            float lr = learning_rate ?? 0.01;
            model.updateMatrix(matrix, targets, lr);
        } else {
            model = new ML::LogisticRegression(model_opts);
            model.fitMatrix(matrix, targets);
        }

        list<hash<ML::LogisticRegressionResult>> predictions = model.predictMatrix(matrix);

        list<auto> events;
        for (int i = 0; i < count; ++i) {
            int row = offset + i;
            push events, <LogisticRegressionEventInfo>{
                "event_type": "logistic-regression",
                "predicted_class": predictions[i].predicted_class,
                "max_probability": predictions[i].max_probability,
                "probabilities": predictions[i].probabilities,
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
        return new HashDeclDataType(TypedHash::forName("DataProviderML::LogisticRegressionEventInfo"));
    }
}
}
