# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreIsolationForestProcessor class definition

/* QoreIsolationForestProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that detects anomalous data points using Isolation Forest
/** Accumulates records in windows and uses the ML::IsolationForest algorithm to
    score each record for anomalousness when the window is full.
    Flushing processes a partial window with at least two records and discards a lone record.

*/
public class QoreIsolationForestProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreIsolationForestProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Field names",
                "short_desc": "Numeric fields to analyze for anomalies",
                "desc": "A comma-separated list of numeric field names from the input records "
                    "to analyze; these are the measurements the algorithm will use to determine "
                    "if a data point is unusual; for example: \"temperature,pressure,humidity\"; "
                    "at least 1 field is required",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Window size",
                "short_desc": "Number of records to analyze together",
                "desc": "The number of records to collect before analyzing them as a group; "
                    "the algorithm learns what is normal from this group and then scores each "
                    "record; larger windows provide more context but use more memory; "
                    "must be at least 2.\n\n"
                    "**Sizing guidance**: use `100`\u2013`500` for most use cases; smaller windows "
                    "detect anomalies faster but may be less accurate",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 256,
            },
            "n_trees": <DataProviderOptionInfo>{
                "display_name": "Number of trees",
                "short_desc": "More trees give more stable results",
                "desc": "The number of random decision trees used to detect anomalies; "
                    "more trees produce more reliable anomaly scores but take longer to "
                    "compute; default: `100`",
                "type": AbstractDataProviderTypeMap."*int",
                "example_value": 100,
            },
            "sample_size": <DataProviderOptionInfo>{
                "display_name": "Sample size",
                "short_desc": "Records sampled per tree",
                "desc": "The number of records randomly sampled to build each tree; smaller "
                    "values make it easier to detect anomalies but may reduce accuracy for "
                    "subtle outliers; should be less than the window size; default: `256`",
                "type": AbstractDataProviderTypeMap."*int",
                "example_value": 256,
            },
            "threshold": <DataProviderOptionInfo>{
                "display_name": "Anomaly threshold",
                "short_desc": "Score cutoff for flagging anomalies",
                "desc": "A value between `0.0` and `1.0` that determines when a record is "
                    "flagged as anomalous; records scoring at or above this threshold are "
                    "classified as anomalies; lower values flag more records as anomalous, "
                    "higher values flag fewer.\n\n"
                    "**Typical values**: `0.5` (standard), `0.6`\u2013`0.7` (conservative \u2014 "
                    "only obvious anomalies); default: `0.5`",
                "type": AbstractDataProviderTypeMap."*float",
                "example_value": 0.5,
            },
        };
    }

    private {
        #! Configured field names
        list<string> fields;

        #! Configured window size
        int window_size;

        #! Number of trees
        int n_trees = 100;

        #! Sample size
        int sample_size = 256;

        #! Anomaly threshold
        float threshold = 0.5;

        #! Accumulated records (list of hashes)
        list<hash<auto>> buffer;

        #! Whether configured
        bool configured = False;
    }

    private discardWindowImpl() {
        buffer = ();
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
        window_size = copts.window_size;
        if (window_size < 2) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size must be >= 2; got %d", window_size);
        }
        if (exists copts.n_trees) {
            n_trees = copts.n_trees;
        }
        if (exists copts.sample_size) {
            sample_size = copts.sample_size;
        }
        if (exists copts.threshold) {
            threshold = copts.threshold;
        }
        buffer = ();
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "isolation-forest";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Detects anomalous data points using the Isolation Forest algorithm; "
            "accumulates records in windows, fits a forest, and scores each record "
            "for anomalousness";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accumulates records; emits scored records when window is full
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreIsolationForestProcessor: not configured; provide constructor options";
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
        # need at least 2 records to fit
        if (buffer.lsize() >= 2) {
            list<auto> results = processWindow(buffer);
            buffer = ();
            return results;
        }
        buffer = ();
        return;
    }

    #! Processes a window of records through Isolation Forest
    private list<auto> processWindow(list<hash<auto>> records) {
        # extract matrix from fields
        list<list<float>> matrix;
        foreach hash<auto> rec in (records) {
            list<float> row;
            foreach string f in (fields) {
                push row, DataProvider::AbstractDataProvider::getFieldValue(rec, f).toFloat();
            }
            push matrix, row;
        }

        # create and fit isolation forest
        ML::IsolationForest iforest({
            "n_trees": n_trees,
            "sample_size": sample_size > matrix.lsize() ? matrix.lsize() : sample_size,
            "threshold": threshold,
        });
        iforest.fitMatrix(matrix);

        # score all records
        list<hash<ML::IsolationForestResult>> scores = iforest.scoreMatrix(matrix);

        # emit one event per record
        list<auto> events;
        for (int i = 0; i < records.lsize(); ++i) {
            hash<auto> record_values;
            foreach string f in (fields) {
                record_values{AbstractDataProviderMLProcessor::getDerivedFieldName(f)} =
                    DataProvider::AbstractDataProvider::getFieldValue(records[i], f);
            }
            push events, <IsolationForestAnomalyEventInfo>{
                "event_type": "isolation-forest",
                "anomaly_score": scores[i].anomaly_score,
                "is_anomaly": scores[i].is_anomaly,
                "average_path_length": scores[i].average_path_length,
                "record_values": record_values,
            };
        }
        return events;
    }

    #! Processes complete shaped windows through Isolation Forest
    private *hash<auto> processCompleteShapeWindows(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreIsolationForestProcessor: not configured; provide constructor options";
        }
        if (buffer || AbstractDataProviderMLProcessor::hasNestedFieldPath(fields)) {
            return;
        }

        int count = DataProvider::AbstractDataProcessor::shapeRecordCount(records, shape);
        if (!count) {
            return {"results": ()};
        }

        hash<auto> field_values = AbstractDataProviderMLProcessor::getShapeFieldValueLists(
            records, shape, fields, count);
        list<auto> events;
        int offset = 0;
        while (offset + window_size <= count) {
            events += processMatrixWindow(field_values, offset, window_size);
            offset += window_size;
        }

        if (offset < count) {
            buffer = AbstractDataProviderMLProcessor::materializeShapeRows(records, shape, offset, count - offset);
        }
        return {"results": events};
    }

    #! Processes one matrix window through Isolation Forest
    private list<auto> processMatrixWindow(hash<auto> field_values, int offset, int count) {
        list<list<float>> matrix = AbstractDataProviderMLProcessor::fieldValueListsToMatrix(
            field_values, fields, offset, count);

        ML::IsolationForest iforest({
            "n_trees": n_trees,
            "sample_size": sample_size > matrix.lsize() ? matrix.lsize() : sample_size,
            "threshold": threshold,
        });
        iforest.fitMatrix(matrix);

        list<hash<ML::IsolationForestResult>> scores = iforest.scoreMatrix(matrix);

        list<auto> events;
        for (int i = 0; i < count; ++i) {
            int row = offset + i;
            push events, <IsolationForestAnomalyEventInfo>{
                "event_type": "isolation-forest",
                "anomaly_score": scores[i].anomaly_score,
                "is_anomaly": scores[i].is_anomaly,
                "average_path_length": scores[i].average_path_length,
                "record_values": AbstractDataProviderMLProcessor::recordValuesFromFieldValueLists(
                    field_values, fields, row),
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
        return new HashDeclDataType(TypedHash::forName("DataProviderML::IsolationForestAnomalyEventInfo"));
    }
}
}
