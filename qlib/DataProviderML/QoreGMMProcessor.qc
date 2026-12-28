# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreGMMProcessor class definition

/** QoreGMMProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that performs probabilistic clustering using Gaussian Mixture Models
/** Accumulates records in windows and uses the ML::GMM algorithm to
    assign each record to a cluster with probability scores.

    A failed run can update an existing model. For exact replay, create a new processor or reload the model.
*/
public class QoreGMMProcessor inherits AbstractDataProviderMLProcessor {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "QoreGMMProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Field names",
                "short_desc": "Numeric fields to use for clustering",
                "desc": "A comma-separated list of numeric field names from the input records "
                    "to use for grouping; for example: \"revenue,frequency,recency\"; "
                    "at least 1 field is required",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Window size",
                "short_desc": "Number of records to cluster together",
                "desc": "The number of records to collect before assigning them to groups "
                    "with probability scores; must be at least 2.\n\n"
                    "**Sizing guidance**: GMM needs more data than k-means for stable "
                    "results; use `100`+ for `2`\u2013`3` groups, `500`+ for `5`+ groups; "
                    "use `full` covariance requires even more data",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 200,
            },
            "n_components": <DataProviderOptionInfo>{
                "display_name": "Number of groups",
                "short_desc": "How many groups to discover",
                "desc": "The number of groups (clusters) the algorithm should find in the "
                    "data; unlike k-means, each record gets a probability for each group "
                    "rather than a hard assignment; must be at least `1` and no more than "
                    "the number of records in the window.\n\n"
                    "**How to choose**: start with `2`\u2013`3` groups and increase if the "
                    "probabilities are spread too evenly (no clear group structure); "
                    "for example, `2` for binary classification, `3`\u2013`5` for multi-segment "
                    "analysis",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 3,
            },
            "online": <DataProviderOptionInfo>{
                "display_name": "Incremental learning",
                "short_desc": "Continuously improve groupings with new data",
                "desc": "When enabled, the first batch of records creates the initial groups "
                    "and each subsequent batch refines them, allowing group definitions to "
                    "evolve as new data arrives. For example, customer segments can shift "
                    "gradually as buying patterns change.\n\n"
                    "When disabled, each batch creates completely new groups from scratch.\n\n"
                    "Default: `True` (enabled)",
                "type": AbstractDataProviderTypeMap."*bool",
            },
            "covariance_type": <DataProviderOptionInfo>{
                "display_name": "Covariance type",
                "short_desc": "How cluster shapes are modeled",
                "desc": "Controls the shape of the clusters that the model can discover; "
                    "default: `full`",
                "type": AbstractDataProviderTypeMap."*string",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "full",
                        "display_name": "Full (elliptical clusters)",
                        "desc": "Allows clusters to be elliptical in any orientation; "
                            "captures correlations between fields but requires more data "
                            "to estimate accurately",
                    },
                    <AllowedValueInfo>{
                        "value": "diagonal",
                        "display_name": "Diagonal (axis-aligned clusters)",
                        "desc": "Clusters are axis-aligned ellipses; faster and more stable "
                            "with limited data but cannot capture correlations between fields",
                    },
                ),
            },
        };
    }

    private {
        #! Configured field names
        list<string> fields;

        #! Configured window size
        int window_size;

        #! Number of components
        int n_components;

        #! Covariance type
        string covariance_type = "full";

        #! Online learning mode
        bool online = True;

        #! Retained GMM instance for online learning
        *ML::GMM gmm_model;
        bool model_at_flush = False;

        #! Accumulated records
        list<hash<auto>> buffer;

        #! Whether configured
        bool configured = False;
    }

    private saveProcessorStateImpl() {
        model_at_flush = exists gmm_model;
    }

    private discardWindowImpl() {
        buffer = ();
        if (!model_at_flush) {
            remove gmm_model;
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
        window_size = copts.window_size;
        if (window_size < 2) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size must be >= 2; got %d", window_size);
        }
        n_components = copts.n_components;
        if (n_components < 1) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("n_components must be >= 1; got %d", n_components);
        }
        if (window_size < n_components) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size (%d) must be >= n_components (%d); GMM requires at least "
                    "as many data points as components", window_size, n_components);
        }
        if (exists copts.covariance_type) {
            covariance_type = copts.covariance_type;
        }
        if (exists copts.online) {
            online = copts.online;
        }
        buffer = ();
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "gmm";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Performs probabilistic clustering using Gaussian Mixture Models; "
            "accumulates records in windows, fits a GMM, and emits cluster "
            "assignments with probability scores for each record";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accumulates records; emits clustered records when window is full
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreGMMProcessor: not configured; provide constructor options";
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
    /** @note If the buffer contains fewer records than \c n_components, the
        records are discarded because GMM requires at least \c n_components
        data points to fit the model. No results are emitted in this case.
    */
    private *list<auto> flushRecordsImpl() {
        if (!configured || !buffer) {
            return;
        }
        if (buffer.lsize() >= n_components) {
            list<auto> results = processWindow(buffer);
            buffer = ();
            return results;
        }
        buffer = ();
        return;
    }

    #! Processes a window of records through GMM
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

        # fit or update the model
        if (!gmm_model) {
            gmm_model = new ML::GMM({
                "n_components": n_components,
                "covariance_type": covariance_type,
            });
            gmm_model.fitMatrix(matrix);
        } else if (online) {
            gmm_model.updateMatrix(matrix);
        } else {
            gmm_model = new ML::GMM({
                "n_components": n_components,
                "covariance_type": covariance_type,
            });
            gmm_model.fitMatrix(matrix);
        }

        # predict cluster assignments
        list<hash<ML::GMMResult>> predictions = gmm_model.predictMatrix(matrix);

        # emit one event per record
        list<auto> events;
        for (int i = 0; i < records.lsize(); ++i) {
            hash<auto> record_values;
            foreach string f in (fields) {
                record_values{AbstractDataProviderMLProcessor::getDerivedFieldName(f)} =
                    DataProvider::AbstractDataProvider::getFieldValue(records[i], f);
            }
            push events, <GMMClusteringEventInfo>{
                "event_type": "gmm",
                "cluster": predictions[i].cluster,
                "max_probability": predictions[i].max_probability,
                "probabilities": predictions[i].probabilities,
                "log_likelihood": predictions[i].log_likelihood,
                "record_values": record_values,
            };
        }
        return events;
    }

    #! Processes complete shaped windows through GMM
    private *hash<auto> processCompleteShapeWindows(auto records, DataProvider::DataProviderShape shape) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreGMMProcessor: not configured; provide constructor options";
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

    #! Processes one matrix window through GMM
    private list<auto> processMatrixWindow(hash<auto> field_values, int offset, int count) {
        list<list<float>> matrix = AbstractDataProviderMLProcessor::fieldValueListsToMatrix(
            field_values, fields, offset, count);

        if (!gmm_model) {
            gmm_model = new ML::GMM({
                "n_components": n_components,
                "covariance_type": covariance_type,
            });
            gmm_model.fitMatrix(matrix);
        } else if (online) {
            gmm_model.updateMatrix(matrix);
        } else {
            gmm_model = new ML::GMM({
                "n_components": n_components,
                "covariance_type": covariance_type,
            });
            gmm_model.fitMatrix(matrix);
        }

        list<hash<ML::GMMResult>> predictions = gmm_model.predictMatrix(matrix);

        list<auto> events;
        for (int i = 0; i < count; ++i) {
            int row = offset + i;
            push events, <GMMClusteringEventInfo>{
                "event_type": "gmm",
                "cluster": predictions[i].cluster,
                "max_probability": predictions[i].max_probability,
                "probabilities": predictions[i].probabilities,
                "log_likelihood": predictions[i].log_likelihood,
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
        return new HashDeclDataType(TypedHash::forName("DataProviderML::GMMClusteringEventInfo"));
    }
}
}
