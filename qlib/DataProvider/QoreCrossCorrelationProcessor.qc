# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreCrossCorrelationProcessor class definition

/* QoreCrossCorrelationProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Pipeline processor that computes time-lagged cross-correlation between two fields
/** Accumulates records in windows and computes the cross-correlation function between
    two fields at various lags to discover delayed relationships.

    @since %DataProvider 3.3
*/
public class QoreCrossCorrelationProcessor inherits AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "QoreCrossCorrelationProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "field_x": <DataProviderOptionInfo>{
                "display_name": "First field",
                "short_desc": "First numeric field name",
                "desc": "The first numeric field for cross-correlation analysis; "
                    "supports dot-notation for nested fields (e.g. `sensor.temperature`)",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "field_y": <DataProviderOptionInfo>{
                "display_name": "Second field",
                "short_desc": "Second numeric field name",
                "desc": "The second numeric field; positive lag means this field is "
                    "delayed relative to `field_x`; "
                    "supports dot-notation for nested fields",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Window size",
                "short_desc": "Number of records per analysis window",
                "desc": "The number of records to accumulate before computing "
                    "cross-correlations.\n\n"
                    "**Sizing guidance**: use at least `50` for basic lag detection, "
                    "`200`+ for reliable results; the window must be at least 4 times "
                    "the maximum lag you expect to find",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 200,
            },
            "max_lag": <DataProviderOptionInfo>{
                "display_name": "Maximum lag",
                "short_desc": "Maximum lag to compute (0 = auto)",
                "desc": "The maximum number of time steps to shift one field relative to "
                    "the other; set to `0` to use `window_size / 4` automatically; "
                    "default: `0` (auto)",
                "type": AbstractDataProviderTypeMap."*int",
                "example_value": 0,
            },
        };
    }

    private {
        #! First field name
        string field_x;

        #! Second field name
        string field_y;

        #! Window size
        int window_size;

        #! Max lag
        int max_lag = 0;

        #! Accumulated records
        list<hash<auto>> buffer;

        #! Window counter
        int window_count = 0;
        int flushed_window_count = 0;

        #! Preferred shape for pending flush output
        DataProviderShape pending_output_shape = DataProviderShape::RowRecords;

        #! True if the pending output shape has been set for buffered records
        bool pending_output_shape_set = False;

        #! True while a shaped bulk block is dispatching through processRecordImpl()
        bool processing_shaped_bulk = False;

        #! Whether configured
        bool configured = False;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    /** @throw CONSTRUCTOR-ERROR the fields coincide, the window has fewer than three records or the maximum lag is negative
    */
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        field_x = copts.field_x;
        field_y = copts.field_y;
        AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "field_x", field_x);
        AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "field_y", field_y);
        if (field_x == field_y) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("field_x and field_y must be different; both are %y", field_x);
        }
        window_size = copts.window_size;
        if (window_size < 3) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("window_size must be >= 3 for cross-correlation; got %d", window_size);
        }
        if (exists copts.max_lag) {
            max_lag = copts.max_lag.toInt();
            if (max_lag < 0) {
                throw "CONSTRUCTOR-ERROR",
                    sprintf("max_lag must be >= 0; got %d", max_lag);
            }
        }
        buffer = ();
        configured = True;
    }

    #! Records the shape of accumulated input for shape-preserving flushes
    private updatePendingOutputShape(DataProviderShape shape) {
        if (!pending_output_shape_set) {
            pending_output_shape = cast<enum<DataProviderShape>>(shape);
            pending_output_shape_set = True;
            return;
        }
        if (pending_output_shape != shape) {
            pending_output_shape = cast<enum<DataProviderShape>>(DataProviderShape::RowRecords);
        }
    }

    #! Clears pending flush shape state
    private clearPendingOutputShape() {
        pending_output_shape = cast<enum<DataProviderShape>>(DataProviderShape::RowRecords);
        pending_output_shape_set = False;
    }

    #! Returns the name of this data provider
    string getName() {
        return "cross-correlation";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Computes time-lagged cross-correlation between two numeric fields to discover "
            "delayed relationships; for example, whether changes in one field predict changes "
            "in another after a delay";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accumulates records; emits cross-correlation when window is full
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR",
                "QoreCrossCorrelationProcessor: not configured; provide constructor options";
        }
        if (!processing_shaped_bulk) {
            updatePendingOutputShape(DataProviderShape::RowRecords);
        }
        push buffer, record;
        if (buffer.lsize() >= window_size) {
            hash<auto> result = computeCrossCorrelation(buffer);
            buffer = ();
            return result;
        }
        return;
    }

    #! Builds remaining buffered results
    private *list<auto> buildFlushRows() {
        if (!configured || !buffer) {
            return;
        }
        if (buffer.lsize() >= 3) {
            hash<auto> result = computeCrossCorrelation(buffer);
            buffer = ();
            return (result,);
        }
        buffer = ();
        return;
    }

    #! Discard the partial window and forget complete windows from this run
    private discardPendingImpl() {
        buffer = ();
        window_count = flushed_window_count;
        clearPendingOutputShape();
    }

    #! Flushes remaining buffered data as row records for direct callers
    private *list<auto> flushRecordsImpl() {
        *list<auto> results = buildFlushRows();
        clearPendingOutputShape();
        flushed_window_count = window_count;
        return results;
    }

    #! Flushes remaining buffered data in the negotiated pipeline shape
    private flushImpl(code enqueue) {
        *list<auto> results = buildFlushRows();
        DataProviderShape output_shape = pending_output_shape;
        clearPendingOutputShape();
        AbstractDataProcessor::emitRecordListShape(results, output_shape, enqueue);
        flushed_window_count = window_count;
    }

    #! Computes cross-correlation from buffered records
    private hash<auto> computeCrossCorrelation(list<hash<auto>> records) {
        window_count++;
        int n = records.lsize();

        # extract values
        list<float> x_vals;
        list<float> y_vals;
        foreach hash<auto> rec in (records) {
            auto xv = AbstractDataProvider::getFieldValue(rec, field_x);
            auto yv = AbstractDataProvider::getFieldValue(rec, field_y);
            push x_vals, exists xv ? xv.toFloat() : 0.0;
            push y_vals, exists yv ? yv.toFloat() : 0.0;
        }

        # compute means
        float x_mean = 0.0;
        float y_mean = 0.0;
        foreach float v in (x_vals) {
            x_mean += v;
        }
        x_mean /= n;
        foreach float v in (y_vals) {
            y_mean += v;
        }
        y_mean /= n;

        # compute normalization factors: sqrt(sum((x - mean)^2))
        # note: we use the full-window sum of squared deviations (not divided by n or n-1)
        # as the normalization denominator; this ensures cross-correlations at all lags are
        # normalized against the same total energy and bounded by [-1, 1]
        float x_var = 0.0;
        float y_var = 0.0;
        foreach float v in (x_vals) {
            float diff = v - x_mean;
            x_var += diff * diff;
        }
        foreach float v in (y_vals) {
            float diff = v - y_mean;
            y_var += diff * diff;
        }
        float x_norm = sqrt(x_var);
        float y_norm = sqrt(y_var);

        # determine max lag
        int ml = max_lag > 0 ? max_lag : n / 4;
        if (ml >= n) {
            ml = n - 1;
        }

        # compute cross-correlation for each lag
        hash<auto> lag_correlations;
        int best_lag = 0;
        float best_corr = 0.0;

        for (int lag = -ml; lag <= ml; ++lag) {
            float cov = 0.0;
            int overlap = 0;
            if (lag >= 0) {
                for (int t = 0; t < n - lag; ++t) {
                    cov += (x_vals[t] - x_mean) * (y_vals[t + lag] - y_mean);
                    overlap++;
                }
            } else {
                for (int t = -lag; t < n; ++t) {
                    cov += (x_vals[t] - x_mean) * (y_vals[t + lag] - y_mean);
                    overlap++;
                }
            }

            float r;
            if (x_norm > 0.0 && y_norm > 0.0 && overlap > 0) {
                r = cov / (x_norm * y_norm);
            } else {
                r = 0.0;
            }

            lag_correlations{string(lag)} = r;

            if (abs(r) > abs(best_corr)) {
                best_corr = r;
                best_lag = lag;
            }
        }

        return <CrossCorrelationEventInfo>{
            "event_type": "cross-correlation",
            "field_x": field_x,
            "field_y": field_y,
            "window_size": window_size,
            "window_count": window_count,
            "max_lag": ml,
            "lag_correlations": lag_correlations,
            "best_lag": best_lag,
            "best_correlation": best_corr,
            "count": n,
        };
    }

    #! Processes records in a given bulk shape
    private *hash<auto> processRecordsBulkShape(hash<auto> records, DataProviderShape shape) {
        updatePendingOutputShape(shape);
        list<auto> results;
        processing_shaped_bulk = True;
        on_exit {
            processing_shaped_bulk = False;
        }
        HashListIterator it(records);
        while (it.next()) {
            *auto result = processRecordImpl(it.getValue());
            if (exists result) {
                if (result.typeCode() == NT_LIST) {
                    results += result;
                } else {
                    push results, result;
                }
            }
        }
        if (!results) {
            return;
        }
        return AbstractDataProcessor::recordsToHashList(results);
    }

    #! Processes records in bulk (hash-of-lists) format
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        return processRecordsBulkShape(records, DataProviderShape::HashOfLists);
    }

    #! Processes DataFrame or BufferColumns input from selected top-level columns only
    private *hash<auto> processColumnarRecordsShape(auto records, DataProviderShape shape, hash<auto> columns) {
        updatePendingOutputShape(shape);
        int record_count = AbstractDataProcessor::shapeRecordCount(records, shape);
        list<auto> results;
        processing_shaped_bulk = True;
        on_exit {
            processing_shaped_bulk = False;
        }
        for (int i = 0; i < record_count; ++i) {
            hash<auto> record;
            record{field_x} = columns{field_x}[i];
            record{field_y} = columns{field_y}[i];
            *auto result = processRecordImpl(record);
            if (exists result) {
                if (result.typeCode() == NT_LIST) {
                    results += result;
                } else {
                    push results, result;
                }
            }
        }
        if (!results) {
            return;
        }
        return AbstractDataProcessor::recordsToHashList(results);
    }

    #! Processes data in an explicitly negotiated shape
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::HashOfLists:
                return processRecordsBulkShape(records, shape);
            case DataProviderShape::BufferColumns:
            case DataProviderShape::DataFrameBlock: {
                list<string> fields = (field_x, field_y);
                *hash<auto> columns = AbstractDataProcessor::getTopLevelShapeColumns(records, shape, fields);
                if (columns && columns.size() == fields.size()) {
                    return AbstractDataProcessor::convertHashListResultShape(
                        processColumnarRecordsShape(records, shape, columns), shape);
                }
                return AbstractDataProcessor::convertHashListResultShape(
                    processRecordsBulkShape(AbstractDataProcessor::convertShape(
                        records, shape, DataProviderShape::HashOfLists)[0], shape), shape);
            }
            case DataProviderShape::RowRecords:
                return processRecordImpl(records);
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s cannot process unsupported data shape %s",
            self.className(), AbstractDataProcessor::shapeName(shape));
    }

    #! Supports bulk API
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns supported input shapes
    private list<DataProviderShape> supportedInputShapesImpl() {
        return (DataProviderShape::DataFrameBlock, DataProviderShape::BufferColumns,
            DataProviderShape::HashOfLists, DataProviderShape::RowRecords);
    }

    #! Returns supported output shapes
    private list<DataProviderShape> supportedOutputShapesImpl() {
        return (DataProviderShape::DataFrameBlock, DataProviderShape::BufferColumns,
            DataProviderShape::HashOfLists, DataProviderShape::RowRecords);
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_AGGREGATE;
    }

    #! Returns the output type
    private *AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return new HashDeclDataType(TypedHash::forName("DataProvider::CrossCorrelationEventInfo"));
    }
}
}
