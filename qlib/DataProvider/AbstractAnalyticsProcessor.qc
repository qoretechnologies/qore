# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractAnalyticsProcessor class definition

/* AbstractAnalyticsProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

/** @defgroup analytics_mode_constants Analytics Processor Mode Constants
    @since %DataProvider 3.3
*/
#/@{
#! Window-level analytics: accumulate records, emit one event per field per window
public const ANALYTICS_MODE_WINDOW = 0;
#! Record-level analytics: emit one event per record per field, maintaining a sliding window
public const ANALYTICS_MODE_RECORD = 1;
#/@}

#! The statistics of the sliding window of a field before its current value (record-level processors)
/** Given to AbstractAnalyticsProcessor::analyzeRecordStats() by the processors whose
    AbstractAnalyticsProcessor::usesWindowStats() returns @ref True: the window holds the values seen before the
    current one, at most the window size of them, as the \a history list of AbstractAnalyticsProcessor::analyzeRecord()
    does

    @since %DataProvider 3.20
*/
public hashdecl AnalyticsWindowStats {
    #! The number of values in the window
    int n = 0;
    #! The sum of the values in the window: their exact sum rounded once to the nearest float
    /** 0 for a processor whose AbstractAnalyticsProcessor::usesWindowSums() returns @ref False, as \c mean
    */
    float sum = 0.0;
    #! The mean of the values in the window (0 for an empty window)
    /** The sum of the values rounded once from their exact sum, divided by their number: see
        AbstractAnalyticsProcessor::getListWindowStats()
    */
    float mean = 0.0;
    #! The most recent value of the window, if any
    *float last;
    #! The oldest value of the window, if any, which the current value replaces when the window is full
    *float oldest;
}

#! Base analytics event hashdecl with common fields
/** @since %DataProvider 3.3
*/
public hashdecl AnalyticsEventInfo {
    #! The type of analytics event (e.g. "statistics", "moving-average", "trend", "anomaly")
    string event_type;
    #! The field this event was computed for: its field path as it is given in the \c fields option
    /** The @ref dpql_field_paths "field path" is written as it is given: dots separate its keys, and a dot that is
        part of a key is escaped, so the key \c Unit.Price is <tt>Unit\\.Price</tt> and the key \c id of the key
        \c order is \c order.id.  The path names the field without ambiguity and can be given back to the processor
        as it is; @ref AbstractDataProvider::getFieldPath() gives its keys, and
        @ref AbstractDataProvider::getFieldPathDisplayName() the name to show for it (\c Unit.Price)
    */
    string field;
    #! The configured window size
    int window_size;
    #! The total number of windows or records processed for this field
    int window_count;
}

#! Statistics event hashdecl for running statistics analytics
/** @since %DataProvider 3.3
*/
public hashdecl StatisticsEventInfo inherits AnalyticsEventInfo {
    #! Number of values in this window
    int count;
    #! Sum of values in this window
    float sum;
    #! Mean (average) of values in this window
    float avg;
    #! Minimum value in this window
    float min_val;
    #! Maximum value in this window
    float max_val;
    #! Sample standard deviation of values in this window
    float stddev;
    #! Sample variance of values in this window
    float variance;
}

#! Moving average event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl MovingAverageEventInfo inherits AnalyticsEventInfo {
    #! Simple moving average over the window
    float sma;
    #! Exponential moving average
    float ema;
    #! The alpha parameter used for EMA
    float ema_alpha;
}

#! Trend analysis event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl TrendEventInfo inherits AnalyticsEventInfo {
    #! Slope of the linear regression line
    float slope;
    #! Y-intercept of the linear regression line
    float intercept;
    #! R-squared (coefficient of determination)
    float r_squared;
    #! Trend direction: "rising", "falling", or "flat"
    string direction;
}

#! Anomaly detection event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl AnomalyEventInfo inherits AnalyticsEventInfo {
    #! Z-score of the current value
    float z_score;
    #! Configured anomaly threshold
    float threshold;
    #! Whether the value is considered anomalous
    bool is_anomaly;
    #! The actual record value that was tested
    float record_value;
    #! Mean of the current window
    float mean;
    #! Standard deviation of the current window
    float stddev;
}

#! Percentile/quantile event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl PercentileEventInfo inherits AnalyticsEventInfo {
    #! Percentile values keyed by name (e.g. "p25", "p50", "p75", etc.)
    hash<auto> percentiles;
    #! Interquartile range (P75 - P25)
    float iqr;
    #! Minimum value in the window
    float min_val;
    #! Maximum value in the window
    float max_val;
    #! Skewness of the distribution (0 = symmetric, positive = right-skewed)
    float skewness;
    #! Excess kurtosis of the distribution (0 = normal/mesokurtic; Fisher's definition)
    float kurtosis;
    #! Number of values in the window
    int count;
}

#! Correlation event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl CorrelationEventInfo {
    #! Event type identifier
    string event_type = "correlation";
    #! Window size used
    int window_size;
    #! Number of windows processed
    int window_count;
    #! Pairwise correlations keyed by <tt>fieldA_fieldB</tt>: the field paths of the two fields joined with \c _
    /** Each pair is given once, its first field being the one given first in the \c fields option.  Each field is
        its @ref dpql_field_paths "field path" as it is given in the \c fields option, with a dot that is part of a
        key escaped: the fields \c order.id and <tt>Unit\\.Price</tt> give the key <tt>order.id_Unit\\.Price</tt>.
        Each pair has its own key: fields that would give two pairs the same key (\c a, \c a_b, \c b_c and \c c,
        where \c a with \c b_c and \c a_b with \c c both give \c a_b_c) are refused when the processor is created
    */
    hash<auto> correlations;
    #! Full correlation matrix: <tt>matrix{fieldA}{fieldB}</tt> is the correlation of two fields
    /** Both levels are keyed by the @ref dpql_field_paths "field paths" as they are given in the \c fields option,
        with a dot that is part of a key escaped (<tt>Unit\\.Price</tt>); the path \c order.id is the one key
        \c "order.id".  The correlation of a field with itself is \c 1.0
    */
    hash<auto> matrix;
    #! Number of values in the window
    int count;
}

#! Cross-correlation event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl CrossCorrelationEventInfo {
    #! Event type identifier
    string event_type = "cross-correlation";
    #! The first field: its field path as it is given in the \c field_x option
    /** The @ref dpql_field_paths "field path" is written as it is given, with a dot that is part of a key escaped
        (<tt>Unit\\.Price</tt>); @ref AbstractDataProvider::getFieldPathDisplayName() gives the name to show for it
    */
    string field_x;
    #! The second field: its field path as it is given in the \c field_y option
    /** The @ref dpql_field_paths "field path" is written as it is given, with a dot that is part of a key escaped
        (<tt>Unit\\.Price</tt>); @ref AbstractDataProvider::getFieldPathDisplayName() gives the name to show for it
    */
    string field_y;
    #! Window size used
    int window_size;
    #! Number of windows processed
    int window_count;
    #! Maximum lag computed
    int max_lag;
    #! Correlation at each lag keyed by lag string (e.g. "-3", "0", "2")
    hash<auto> lag_correlations;
    #! Lag with the strongest absolute correlation
    int best_lag;
    #! Correlation value at the best lag
    float best_correlation;
    #! Number of values in the window
    int count;
}

#! Histogram event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl HistogramEventInfo inherits AnalyticsEventInfo {
    #! Bin edge values (N+1 edges for N bins)
    list<float> bin_edges;
    #! Count of values in each bin
    list<int> bin_counts;
    #! Normalized frequencies (sum to 1.0)
    list<float> bin_frequencies;
    #! Width of each bin (for uniform binning)
    float bin_width;
    #! Number of values in the window
    int count;
}

#! Rate of change event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl RateOfChangeEventInfo inherits AnalyticsEventInfo {
    #! The actual record value
    float record_value;
    #! First derivative (rate of change)
    float rate_of_change;
    #! Second derivative (acceleration)
    float acceleration;
    #! Percentage change relative to previous value
    float percent_change;
}

#! EWMA control chart event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl EWMAControlChartEventInfo inherits AnalyticsEventInfo {
    #! The actual record value
    float record_value;
    #! Current EWMA statistic
    float ewma;
    #! Upper control limit
    float ucl;
    #! Lower control limit
    float lcl;
    #! Center/target line
    float center;
    #! Whether the EWMA is outside control limits
    bool out_of_control;
    #! Signal classification: "normal", "upper_violation", or "lower_violation"
    string signal;
}

#! Seasonality detection event hashdecl
/** @since %DataProvider 3.3
*/
public hashdecl SeasonalityDetectionEventInfo inherits AnalyticsEventInfo {
    #! Whether significant periodicity was detected
    bool has_seasonality;
    #! Strongest detected period (0 if none)
    int dominant_period;
    #! Autocorrelation at the dominant period
    float dominant_correlation;
    #! All significant periods with their correlations
    list<hash<auto>> periods;
    #! Full autocorrelation function values
    list<float> autocorrelation;
}

#! Abstract base class for streaming analytics pipeline processors
/** Analytics processors accumulate data in windows and emit analytics events.
    They inherit from @ref AbstractDataProvider and support two emission modes:
    - Window-level: accumulate N records, emit one event per field per window
    - Record-level: emit one event per record per field, maintaining a sliding window

    @since %DataProvider 3.3
*/
public class AbstractAnalyticsProcessor inherits AbstractDataProvider {
    public {
        #! Base constructor options shared by all analytics processors
        const hash<string, hash<DataProviderOptionInfo>> BaseConstructorOptions = {
            "fields": <DataProviderOptionInfo>{
                "display_name": "Field names",
                "short_desc": "Field names to analyze",
                "desc": "A list of field names to compute analytics for; "
                    "each field must contain numeric values in the input records; "
                    "supports dot-notation for nested fields (e.g. `sensor.temperature`)",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "required": True,
                "input_field_names": True,
            },
            "window_size": <DataProviderOptionInfo>{
                "display_name": "Window size",
                "short_desc": "Number of records in each analytics window",
                "desc": "The number of records to accumulate in each analytics window; "
                    "for window-level processors, an event is emitted when the window is full; "
                    "for record-level processors, this controls the sliding window size.\n\n"
                    "**Sizing guidance**: use `20`\u2013`50` for real-time alerting where fast "
                    "response matters, `100`\u2013`500` for general trend and statistics analysis, "
                    "or `1000`+ for high-frequency data where you need stable long-term "
                    "statistics; the window must be large enough to capture at least one full "
                    "cycle of any pattern you want to detect",
                "type": AbstractDataProviderTypeMap."int",
                "required": True,
                "example_value": 100,
            },
        };
    }

    private {
        #! List of field names to analyze
        list<string> fields;

        #! Configured window size
        int window_size;

        #! Per-field circular buffers of accumulated values
        hash<string, list<float>> buffers;

        #! Per-field ring buffers of the sliding windows of processors that use window statistics
        /** Filled in order up to the window size; then the value at the field's position in @ref ring_pos is the
            oldest
        */
        hash<string, list<float>> ring_vals;

        #! Per-field position of the oldest value of a full ring buffer
        hash<string, int> ring_pos;

        #! Per-field exact sums of the finite values of the ring buffer
        transient hash<string, AnalyticsExactSum> ring_sums;

        #! Per-field numbers of the values of the ring buffer that are not finite: keys \c pinf, \c ninf and \c nan
        transient hash<string, hash<string, int>> ring_special;

        #! Whether the ring buffers keep the exact sums of their windows: usesWindowSums(), read at the first value
        *bool ring_sums_used;

        #! Whether the concrete class can bypass per-value dispatch for complete windows
        transient *bool dense_windows;

        #! Per-field total record counts
        hash<string, int> counts = {};

        #! Per-field window counts (number of completed windows or record events)
        hash<string, int> window_counts = {};

        #! Counts as of the last completed flush
        hash<string, int> flushed_counts = {};
        hash<string, int> flushed_window_counts = {};

        #! Preferred shape for pending flush output
        DataProviderShape pending_output_shape = DataProviderShape::RowRecords;

        #! True if the pending output shape has been set for buffered records
        bool pending_output_shape_set = False;

        #! True while a shaped bulk block is dispatching through processRecordImpl()
        bool processing_shaped_bulk = False;

        #! Flag indicating if the processor has been configured
        bool configured = False;
    }

    #! Returns the analytics mode for this processor
    /** @return @ref ANALYTICS_MODE_WINDOW or @ref ANALYTICS_MODE_RECORD
    */
    abstract int getAnalyticsMode();

    #! Analyzes a complete window of values for a field (window-level processors)
    /** @param field the field name
        @param values the list of values in the window
        @param total_count the total number of values seen for this field

        @return a hash with the analytics results
    */
    abstract hash<auto> analyzeWindow(string field, list<float> values, int total_count);

    #! Analyzes a single record value in the context of the sliding window (record-level processors)
    /** @param field the field name
        @param value the current record value
        @param history the historical sliding window of values (excluding the current value)
        @param total_count the total number of values seen for this field

        @return a hash with the analytics results

        @note The @a history parameter contains only values seen @em before the current record.
        This is important for anomaly detection where statistics must be computed from historical
        data only, to avoid the test value dampening its own anomaly score.
    */
    abstract hash<auto> analyzeRecord(string field, float value, list<float> history, int total_count);

    #! Returns the output type for the analytics events
    /** @return the output type for the analytics events produced by this processor
    */
    abstract AbstractDataProviderType getAnalyticsOutputType();

    #! Initializes the analytics processor with the given options
    /** Called by subclass constructors after checkOptions().

        @param options the options hash from the constructor
        @param constructor_options the constructor option definitions to validate against
    */
    initAnalytics(hash<auto> options, hash<auto> constructor_options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", constructor_options, options);
        # parse field names (supports both comma-separated strings and lists)
        fields = AbstractDataProvider::parseFieldList(
            AbstractDataProvider::getFieldListOption(options, copts, "fields"));
        if (!fields) {
            throw "CONSTRUCTOR-ERROR", "no valid field names provided in 'fields' option";
        }
        AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "fields", fields);
        window_size = copts.window_size;
        if (window_size < 1) {
            throw "CONSTRUCTOR-ERROR", sprintf("window_size must be >= 1; got %d", window_size);
        }
        # initialize per-field state
        foreach string field in (fields) {
            buffers{field} = ();
            counts{field} = 0;
            window_counts{field} = 0;
        }
        flushed_counts = counts;
        flushed_window_counts = window_counts;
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

    #! Returns data provider static info
    /** Must be overridden in subclasses to return the appropriate ProviderInfo
    */
    abstract hash<DataProviderInfo> getStaticInfoImpl();

    #! Processes a single record and returns the result
    private *auto processRecordImpl(auto record) {
        if (!configured) {
            throw "PROCESSOR-ERROR", sprintf("%s: not configured; provide constructor options", self.className());
        }
        if (!processing_shaped_bulk) {
            updatePendingOutputShape(DataProviderShape::RowRecords);
        }
        list<auto> events;
        foreach string field in (fields) {
            auto raw = AbstractDataProvider::getFieldValue(record, field);
            *auto event = processFieldValue(field, raw);
            if (exists event) {
                push events, event;
            }
        }
        if (!events) {
            return;
        }
        if (events.lsize() == 1) {
            return events[0];
        }
        return events;
    }

    #! Returns True if this record-level processor computes its events from the statistics of the window
    /** A record-level processor that returns @ref True gets the statistics of its sliding window from
        analyzeRecordStats() at a constant cost per record, instead of a copy of the window in the history list of
        analyzeRecord(), whose cost grows with the window size; the default returns @ref False

        @since %DataProvider 3.20
    */
    private bool usesWindowStats() {
        return False;
    }

    #! Returns True if analyzeRecordStats() uses the sum or the mean of the window statistics
    /** When it returns @ref False, the ring buffer keeps no exact sum of its window, and the statistics given to
        analyzeRecordStats() have only their \c n, \c last and \c oldest members (\c sum and \c mean are 0); it is
        read once, when the first value is added to a ring buffer; the default returns @ref True

        @since %DataProvider 3.20
    */
    private bool usesWindowSums() {
        return True;
    }

    #! Analyzes a single record value with the statistics of its sliding window (record-level processors)
    /** Called instead of analyzeRecord() when usesWindowStats() returns @ref True

        @param field the field name
        @param value the current record value
        @param stats the statistics of the window of the values seen before the current one
        @param total_count the total number of values seen for this field

        @return a hash with the analytics results

        @since %DataProvider 3.20
    */
    hash<auto> analyzeRecordStats(string field, float value, hash<AnalyticsWindowStats> stats, int total_count) {
        throw "PROCESSOR-ERROR", sprintf("%s: analyzeRecordStats() is not implemented", self.className());
    }

    #! Returns the statistics of a list of values, as a window of a record-level processor
    /** The sum is the exact sum of the values rounded once to the nearest float, and the mean that sum divided by
        the number of values (rounded again): a small value next to large values that cancel is kept (the mean of
        @c 2, @c 1e20 and @c -1e20 is @c 2/3), and the result depends only on the values of the window, not on
        their order nor on how the window was filled.  When the exact sum of finite values is beyond the range of a
        float, the sum is infinite and the mean is computed from the exact sum scaled by 2<sup>-64</sup>, so that
        the mean of values near the largest float is finite.  A NaN, or both an infinite and a negative infinite
        value, give a NaN sum and mean; otherwise an infinite value gives an infinite sum and mean of its sign.

        @since %DataProvider 3.20
    */
    static hash<AnalyticsWindowStats> getListWindowStats(list<float> values) {
        int n = values.lsize();
        if (!n) {
            return <AnalyticsWindowStats>{};
        }
        AnalyticsExactSum acc();
        hash<string, int> special = {"pinf": 0, "ninf": 0, "nan": 0};
        foreach float v in (values) {
            AbstractAnalyticsProcessor::addWindowValue(acc, \special, v, 1);
        }
        return AbstractAnalyticsProcessor::makeWindowStats(acc, special, n, values[n - 1], values[0]);
    }

    #! Adds a value to (@a sign 1) or removes it from (@a sign -1) an exact sum and the counts of special values
    private static addWindowValue(AnalyticsExactSum acc, reference<hash<string, int>> special, float v, int sign) {
        if (v.nanp()) {
            special.nan += sign;
        } else if (v.infp()) {
            if (v > 0.0) {
                special.pinf += sign;
            } else {
                special.ninf += sign;
            }
        } else {
            acc.add(v, sign);
        }
    }

    #! Returns the statistics of a window from its exact sum and its special values
    private static hash<AnalyticsWindowStats> makeWindowStats(AnalyticsExactSum acc, hash<string, int> special,
            int n, float last, float oldest) {
        float sum;
        float mean;
        if (special.nan || (special.pinf && special.ninf)) {
            sum = mean = @nan@;
        } else if (special.pinf) {
            sum = mean = @inf@;
        } else if (special.ninf) {
            sum = mean = -@inf@;
        } else {
            sum = acc.getRounded();
            if (sum.infp()) {
                # the exact sum of finite values is beyond the range of a float: the mean of the sum scaled by 2^-64
                mean = (acc.getRounded(64) / n) * pow(2.0, 64);
            } else {
                mean = sum / n;
            }
        }
        return <AnalyticsWindowStats>{
            "n": n,
            "sum": sum,
            "mean": mean,
            "last": last,
            "oldest": oldest,
        };
    }

    #! Returns the statistics of the ring buffer of a field
    /** The same statistics as getListWindowStats() of the values of the ring buffer, at a cost that does not depend
        on the window size after the first read following deserialization
    */
    private hash<AnalyticsWindowStats> getRingStats(string field) {
        if (!exists ring_sums_used) {
            ring_sums_used = usesWindowSums();
        }
        if (ring_sums_used && !ring_sums{field}) {
            ring_sums{field} = new AnalyticsExactSum();
            ring_special{field} = {"pinf": 0, "ninf": 0, "nan": 0};
            # The private accumulator and special counts are derived from the serialized ring.
            # Rebuild them once before reading the first statistics after deserialization.
            foreach float v in (ring_vals{field}) {
                AbstractAnalyticsProcessor::addWindowValue(ring_sums{field}, \ring_special{field}, v, 1);
            }
        }
        int n = ring_vals{field}.lsize();
        if (!n) {
            return <AnalyticsWindowStats>{};
        }
        int pos = ring_pos{field} ?? 0;
        if (!ring_sums_used) {
            # the processor uses neither the sum nor the mean of the window
            return <AnalyticsWindowStats>{
                "n": n,
                "last": ring_vals{field}[(pos + n - 1) % n],
                "oldest": ring_vals{field}[pos],
            };
        }
        return AbstractAnalyticsProcessor::makeWindowStats(ring_sums{field}, ring_special{field}, n,
            ring_vals{field}[(pos + n - 1) % n], ring_vals{field}[pos]);
    }

    #! Adds a value to the ring buffer of a field, replacing its oldest value when it is full
    /** The oldest value is removed from the exact sum before the value is added, when the processor uses the sums
        (usesWindowSums())
    */
    private addRingValue(string field, float value) {
        int n = ring_vals{field}.lsize();
        if (n < window_size) {
            push ring_vals{field}, value;
        } else {
            int pos = ring_pos{field} ?? 0;
            if (ring_sums_used) {
                AbstractAnalyticsProcessor::addWindowValue(ring_sums{field}, \ring_special{field},
                    ring_vals{field}[pos], -1);
            }
            ring_vals{field}[pos] = value;
            ring_pos{field} = (pos + 1) % n;
        }
        if (ring_sums_used) {
            AbstractAnalyticsProcessor::addWindowValue(ring_sums{field}, \ring_special{field}, value, 1);
        }
    }

    #! Empties the ring buffer of a field
    private clearRing(string field) {
        remove ring_vals{field};
        remove ring_pos{field};
        remove ring_sums{field};
        remove ring_special{field};
    }

    #! Processes one analytics field value
    private *hash<auto> processFieldValue(string field, auto raw) {
        if (!exists raw) {
            return;
        }
        int tc = raw.typeCode();
        float value;
        if (tc == NT_INT || tc == NT_FLOAT || tc == NT_NUMBER) {
            value = raw.toFloat();
        } else if (tc == NT_STRING) {
            if (!regex(raw, "^-?\\d+(\\.\\d+)?([eE][+-]?\\d+)?$")) {
                # skip non-numeric string values
                return;
            }
            value = raw.toFloat();
        } else if (tc == NT_BOOLEAN) {
            value = raw ? 1.0 : 0.0;
        } else {
            # skip unsupported types
            return;
        }
        counts{field}++;
        if (getAnalyticsMode() == ANALYTICS_MODE_WINDOW) {
            push buffers{field}, value;
            if (buffers{field}.lsize() >= window_size) {
                window_counts{field}++;
                hash<auto> event = analyzeWindow(field, buffers{field}, counts{field});
                buffers{field} = ();
                return event;
            }
            return;
        }

        if (usesWindowStats()) {
            # the statistics of the values before this one, then the value is added to the window
            hash<AnalyticsWindowStats> stats = getRingStats(field);
            addRingValue(field, value);
            window_counts{field}++;
            return analyzeRecordStats(field, value, stats, counts{field});
        }

        # record-level mode: capture historical window before adding current value
        list<float> history = buffers{field};
        push buffers{field}, value;
        if (buffers{field}.lsize() > window_size) {
            shift buffers{field};
        }
        window_counts{field}++;
        return analyzeRecord(field, value, history, counts{field});
    }

    #! Builds event records from any remaining buffered data
    private *list<auto> buildFlushRows() {
        if (!configured) {
            return;
        }
        # A record processor has already emitted every value. Its history only supplies context for
        # the next record. Replaying it here would duplicate events and advance running state again.
        if (getAnalyticsMode() == ANALYTICS_MODE_RECORD) {
            foreach string field in (fields) {
                buffers{field} = ();
                clearRing(field);
            }
            return;
        }

        list<auto> events;
        foreach string field in (fields) {
            list<float> values = buffers{field};
            if (values) {
                window_counts{field}++;
                hash<auto> event = analyzeWindow(field, values, counts{field});
                push events, event;
                buffers{field} = ();
                clearRing(field);
            }
        }
        return events ? events : NOTHING;
    }

    #! Save the state that continues across complete windows, once per flush
    private saveWindowState() {
        flushed_counts = counts;
        flushed_window_counts = window_counts;
        saveRunningStateImpl();
    }

    #! Subclasses with running statistics save them here
    private saveRunningStateImpl() {
    }

    #! Restore the running statistics saved by saveRunningStateImpl()
    private restoreRunningStateImpl() {
    }

    #! Drop partial windows without analyzing them or emitting events
    private discardPendingImpl() {
        foreach string field in (fields) {
            buffers{field} = ();
            clearRing(field);
        }
        counts = flushed_counts;
        window_counts = flushed_window_counts;
        clearPendingOutputShape();
        restoreRunningStateImpl();
    }

    #! Flushes any remaining buffered data as row records for direct callers
    private *list<auto> flushRecordsImpl() {
        *list<auto> events = buildFlushRows();
        clearPendingOutputShape();
        saveWindowState();
        return events;
    }

    #! Flushes any remaining buffered data in the negotiated pipeline shape
    private flushImpl(code enqueue) {
        *list<auto> events = buildFlushRows();
        DataProviderShape output_shape = pending_output_shape;
        clearPendingOutputShape();
        AbstractDataProcessor::emitRecordListShape(events, output_shape, enqueue);
        saveWindowState();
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

    #! The shortcut bypasses overridable methods. Even a namesake in another namespace needs every call.
    private:internal bool usesDenseWindows() {
        if (window_size < 16) {
            return False;
        }
        if (!exists dense_windows) {
            string path = Class::getClass(self).getPathName();
            dense_windows = path == "DataProvider::QoreRunningStatsProcessor"
                || path == "DataProvider::QoreHistogramProcessor"
                || path == "DataProvider::QorePercentileProcessor"
                || path == "DataProvider::QoreTrendAnalysisProcessor"
                || path == "DataProvider::QoreSeasonalityDetectionProcessor";
        }
        return dense_windows;
    }

    #! Called only on an exact built-in window processor
    private hash<auto> analyzeDenseWindow(string field, buffer<float64> values) {
        return analyzeWindow(field, values.toList(), counts{field});
    }

    #! Try a block whose fields finish their windows on the same rows. Do all checks before consuming a value.
    private:internal *hash<auto> denseWindows(hash<auto> columns, int rows, DataProviderShape shape) {
        if (!rows || columns.size() != fields.lsize()) {
            return;
        }
        int carry = buffers{fields[0]}.lsize();
        if (carry >= window_size) {
            return;
        }
        hash<auto> dense;
        foreach string field in (fields) {
            auto column = columns{field};
            if (buffers{field}.lsize() != carry || (column.typeCode() != NT_LIST && column.typeCode() != NT_BUFFER)
                    || column.lsize() != rows) {
                return;
            }
            # Keep the snapshot taken by the row path. The native float64 constructor accepts only ints
            # and floats, converting each int before summation. Gaps and other types need processFieldValue().
            auto data;
            try {
                if (column.fullType() == "buffer<float64>") {
                    data = column.clone();
                } else {
                    list<auto> items = column.typeCode() == NT_BUFFER ? column.toList() : column;
                    data = new buffer<float64>(items);
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "BUFFER-TYPE-ERROR") {
                    return;
                }
                rethrow;
            }
            # Retain scalar special-value semantics. Bound the fourth powers used for kurtosis too.
            float sum = data.sum();
            if (sum.nanp() || sum.infp() || data.min() < -1.0e50 || data.max() > 1.0e50) {
                return;
            }
            dense{field} = data;
        }

        list<auto> results;
        int offset = 0;
        while (offset < rows) {
            int take = min(rows - offset, window_size - carry);
            for (int i = 0; i < fields.lsize(); ++i) {
                string field = fields[i];
                buffer<float64> part = dense{field}.view(offset, take);
                counts{field} += take;
                if (carry || take < window_size) {
                    buffers{field} += part.toList();
                }
                if (carry + take == window_size) {
                    window_counts{field}++;
                    # At a failing analysis the current field already holds the last value. Later fields
                    # have consumed through the previous row. Earlier fields have already been cleared.
                    try {
                        push results, carry ? analyzeWindow(field, buffers{field}, counts{field})
                            : analyzeDenseWindow(field, part);
                    } catch (hash<ExceptionInfo> ex) {
                        if (!carry) {
                            buffers{field} = part.toList();
                        }
                        for (int j = i + 1; j < fields.lsize(); ++j) {
                            string later = fields[j];
                            counts{later} += take - 1;
                            buffers{later} += dense{later}.view(offset, take - 1).toList();
                        }
                        rethrow;
                    }
                    buffers{field} = ();
                }
            }
            offset += take;
            carry = 0;
        }
        return {
            "result": AbstractDataProcessor::convertHashListResultShape(
                results ? AbstractDataProcessor::recordsToHashList(results) : NOTHING, shape),
        };
    }

    #! Processes DataFrame, BufferColumns or hash-of-lists input by reading configured top-level fields directly
    /** @return NOTHING if the block cannot be read by column, in which case the caller processes it row by row,
        otherwise a hash with the key \c "result" holding the events of the block in its shape, or @ref nothing if
        the block produced no event (the block's values were added to the windows: it must not be processed again)
    */
    private *hash<auto> processColumnarRecordsShape(auto records, DataProviderShape shape) {
        updatePendingOutputShape(shape);
        *hash<auto> columns = getAnalyticsFieldColumns(records, shape);
        if (!columns) {
            return;
        }

        int record_count = AbstractDataProcessor::shapeRecordCount(records, shape);
        if (shape != DataProviderShape::HashOfLists && usesDenseWindows()) {
            *hash<auto> processed = denseWindows(columns, record_count, shape);
            if (exists processed) {
                return processed;
            }
        }
        hash<auto> column_values;
        foreach string field in (fields) {
            if (columns.hasKey(field)) {
                column_values{field} = AbstractDataProcessor::columnValuesToList(columns{field}, record_count, field);
            }
        }
        if (!column_values) {
            return;
        }

        list<auto> results;
        for (int i = 0; i < record_count; ++i) {
            foreach string field in (fields) {
                if (!column_values.hasKey(field)) {
                    continue;
                }
                *auto event = processFieldValue(field, column_values{field}[i]);
                if (exists event) {
                    push results, event;
                }
            }
        }
        return {
            "result": AbstractDataProcessor::convertHashListResultShape(
                results ? AbstractDataProcessor::recordsToHashList(results) : NOTHING, shape),
        };
    }

    #! Returns selected top-level input columns for columnar analytics processing
    private *hash<auto> getAnalyticsFieldColumns(auto records, DataProviderShape shape) {
        if (shape == DataProviderShape::HashOfLists) {
            foreach string field in (fields) {
                if (!AbstractDataProvider::isPlainFieldPath(field)) {
                    return;
                }
            }
            hash<auto> columns;
            foreach string field in (fields) {
                if (records.hasKey(field)) {
                    columns{field} = records{field};
                }
            }
            return columns;
        }
        # A date also has an integer buffer, but getColumn() gives dates, which analytics ignores.
        # Only use dense numeric storage for a real DataFrame with plain numeric fields.
        if (shape == DataProviderShape::DataFrameBlock && usesDenseWindows()
                && Class::getClass(records).isEqual(AbstractDataProcessor::getDataFrameClass())) {
            list<string> names = records.columnNames();
            hash<string, string> types = map {names[$#]: $1}, records.dtypes();
            hash<auto> columns;
            foreach string field in (fields) {
                if (!AbstractDataProvider::isPlainFieldPath(field)) {
                    return;
                }
                if (types{field} == "float64" || types{field} == "int64") {
                    columns{field} = records.getColumnBuffer(field);
                } else if (types.hasKey(field)) {
                    columns{field} = records.getColumn(field);
                }
            }
            return columns;
        }
        return AbstractDataProcessor::getTopLevelShapeColumns(records, shape, fields);
    }

    #! Processes data in an explicitly negotiated shape
    /** Analytics processors need record-wise bulk handling so window state and emitted
        event records are derived from logical rows instead of the hash-of-lists block itself.

        @since DataProvider 3.5
    */
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::HashOfLists: {
                # a block read by column is processed once, also when it produces no event
                *hash<auto> shaped_result = processColumnarRecordsShape(records, shape);
                if (exists shaped_result) {
                    return shaped_result.result;
                }
                return processRecordsBulkShape(records, shape);
            }
            case DataProviderShape::BufferColumns:
            case DataProviderShape::DataFrameBlock: {
                # a block read by column is processed once, also when it produces no event
                *hash<auto> shaped_result = processColumnarRecordsShape(records, shape);
                if (exists shaped_result) {
                    return shaped_result.result;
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

    #! Returns True — analytics processors support bulk API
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

    #! Returns the output type for the pipeline processor
    private *AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return getAnalyticsOutputType();
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_ANALYTICS;
    }
}
}

#! The exact sum of finite floats, in fixed point (a Kulisch accumulator)
/** A finite float is an integer multiple of 2<sup>-1074</sup> below 2<sup>1024</sup>: the sum is kept as such a
    multiple, in limbs of 32 bits held in ints, so that adding and removing values is exact whatever their magnitudes
    and signs.  A limb takes the signed parts of the values added to it without carrying them; carries are propagated
    before the limbs could exceed the range of an int and before the sum is read, leaving each limb in
    [-2<sup>31</sup>, 2<sup>31</sup>) (balanced digits: a negative sum does not carry into every higher limb), and
    the sum is read from its non-zero limbs only.  The limbs reach 2<sup>2240</sup> units: room for the sum of more
    than 2<sup>63</sup> values of any magnitude.
*/
class AnalyticsExactSum {
    private:internal {
        #! The limbs, from the least significant: limb i holds the units of 2^(32 * i - 1074)
        list<int> limbs;

        #! The lowest and highest limb changed since the carries were last propagated
        int dirty_lo = -1;
        int dirty_hi = -1;

        #! No limb below this one and none above @ref top is non-zero
        int bottom = Limbs;
        int top = -1;

        #! The number of values added or removed since the carries were last propagated
        int updates = 0;
    }

    public {
        #! The number of limbs
        const Limbs = 70;
        #! The value of a limb's units: 2^32
        const Base = 4294967296;
        #! Half of it: a balanced limb is in [-Half, Half)
        const Half = 2147483648;
        #! The mask of a limb's bits
        const Mask = 4294967295;
        #! The most updates before the carries are propagated: each adds less than 2^32 to a limb in either
        #! direction, and a limb holds less than 2^31 after a propagation, so it stays below 2^49, far from 2^63
        const MaxUpdates = 1 << 16;
    }

    constructor() {
        limbs = map 0, xrange(Limbs);
    }

    #! Adds (@a sign 1) or subtracts (@a sign -1) a finite float exactly
    add(float v, int sign) {
        if (v == 0.0) {
            return;
        }
        if (v < 0.0) {
            v = -v;
            sign = -sign;
        }
        # v = m * 2^(e - 52) with an integer mantissa m below 2^53 (scaled in two steps for subnormal values,
        # whose scale factor is beyond the range of a float)
        int e = int(logb(v));
        int s = 52 - e;
        float f = v;
        if (s > 1000) {
            f *= pow(2.0, 600);
            s -= 600;
        }
        int m = int(f * pow(2.0, s));
        # the position of its lowest bit, in units of 2^-1074; a subnormal value has trailing zero bits below them
        int p = e - 52 + 1074;
        if (p < 0) {
            m >>= -p;
            p = 0;
        }
        int i = p / 32;
        int o = p % 32;
        int l0 = (m & ((1 << (32 - o)) - 1)) << o;
        int rest = m >> (32 - o);
        limbs[i] += sign * l0;
        limbs[i + 1] += sign * (rest & Mask);
        limbs[i + 2] += sign * (rest >> 32);
        if (dirty_lo < 0 || i < dirty_lo) {
            dirty_lo = i;
        }
        if (i + 2 > dirty_hi) {
            dirty_hi = i + 2;
        }
        if (++updates >= MaxUpdates) {
            normalize();
        }
    }

    #! Returns the sum rounded to the nearest float (ties to even), the sum scaled by 2^-@a scale first
    /** @param scale a power of two to divide the sum by before it is rounded (exactly: the bits below the result's
        precision take part in the rounding)

        @return the rounded sum; an infinite value if it is beyond the range of a float; 0.0 for an exact sum of
        zero
    */
    float getRounded(int scale = 0) {
        normalize();
        while (top >= 0 && !limbs[top]) {
            --top;
        }
        if (top < 0) {
            bottom = Limbs;
            return 0.0;
        }
        while (!limbs[bottom]) {
            ++bottom;
        }
        # the sign is that of the highest non-zero balanced limb; the magnitude in limbs of [0, 2^32) from the
        # bottom limb (index 0 of mag)
        float sign = limbs[top] < 0 ? -1.0 : 1.0;
        list<int> mag = sign < 0.0 ? (map -$1, limbs[bottom..top]) : limbs[bottom..top];
        int h = top - bottom;
        int carry = 0;
        for (int j = 0; j <= h; ++j) {
            int x = mag[j] + carry;
            carry = x >> 32;
            mag[j] = x & Mask;
        }
        while (!mag[h]) {
            --h;
        }
        # the number of bits of the magnitude above the bottom limb (logb() of a limb below 2^32 is exact)
        int bits = 32 * h + int(logb(float(mag[h]))) + 1;
        # the unit of the lowest bit of mag
        int unit = 32 * bottom - 1074 - scale;
        if (bits <= 53) {
            # an integer of at most 53 bits: exact as a float, then scaled exactly by a power of two
            return sign * AnalyticsExactSum::scale2(float(AnalyticsExactSum::getBits(mag, 0, bits)), unit);
        }
        # the 53 bits of the mantissa and the next one, which decides the rounding with the bits below it
        int low = bits - 54;
        int q = AnalyticsExactSum::getBits(mag, low, 54);
        bool round = (q & 1) == 1;
        int mant = q >> 1;
        int exp = low + 1 + unit;
        if (round && ((mant & 1) || AnalyticsExactSum::anyBits(mag, low))) {
            ++mant;
            if (mant == (1 << 53)) {
                mant = 1 << 52;
                ++exp;
            }
        }
        # beyond the largest float: 2^52 * 2^972 is 2^1024
        if (exp > 971) {
            return sign * @inf@;
        }
        return sign * AnalyticsExactSum::scale2(float(mant), exp);
    }

    #! Propagates the carries: every limb but the highest is then in [-2^31, 2^31)
    private normalize() {
        if (dirty_lo < 0) {
            return;
        }
        int carry = 0;
        int j = dirty_lo;
        for (; j < Limbs - 1; ++j) {
            int x = limbs[j] + carry;
            carry = (x + Half) >> 32;
            limbs[j] = x - carry * Base;
            if (j >= dirty_hi && !carry) {
                break;
            }
        }
        if (j == Limbs - 1) {
            limbs[j] += carry;
        }
        if (j > top) {
            top = j;
        }
        if (dirty_lo < bottom) {
            bottom = dirty_lo;
        }
        dirty_lo = dirty_hi = -1;
        updates = 0;
    }

    #! Returns @a count bits of the limbs from bit @a low (at most 62 bits)
    private static int getBits(list<int> mag, int low, int count) {
        int result = 0;
        for (int j = low / 32; j <= (low + count - 1) / 32; ++j) {
            int sh = 32 * j - low;
            result |= sh >= 0 ? mag[j] << sh : mag[j] >> -sh;
        }
        return result & ((1 << count) - 1);
    }

    #! Returns True if any bit of the limbs below bit @a low is set
    private static bool anyBits(list<int> mag, int low) {
        int j = low / 32;
        if (mag[j] & ((1 << (low % 32)) - 1)) {
            return True;
        }
        while (--j >= 0) {
            if (mag[j]) {
                return True;
            }
        }
        return False;
    }

    #! Returns @a v * 2^@a e, exact when the result is a float (in two steps for factors beyond the range of a float)
    private static float scale2(float v, int e) {
        if (e < -1000) {
            return v * pow(2.0, -600) * pow(2.0, e + 600);
        }
        if (e > 1000) {
            return v * pow(2.0, 600) * pow(2.0, e - 600);
        }
        return v * pow(2.0, e);
    }
}
