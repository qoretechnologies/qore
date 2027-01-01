# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QoreGroupByProcessor class definition

/* QoreGroupByProcessor.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Parsed aggregate specification for the group-by processor
/** @since %DataProvider 3.3
*/
public hashdecl GroupByAggSpec {
    #! Output field name for the aggregate result
    string output_name;
    #! Aggregate operation: count, sum, avg, min, max, first, last
    string op;
    #! Source field name (NOTHING for count())
    *string field;
}

#! Pipeline processor that groups records by field values and computes aggregate functions per group
/** Groups records by one or more field values and computes aggregate functions (count, sum, avg,
    min, max, first, last) per group. All records are accumulated during processing; results are
    emitted on flush with one output record per group containing the group field values and
    computed aggregates.

    @par Aggregate Expression Format
    Comma-separated expressions in the format @c name=op(field) or @c op(field):
    - @c count() — count of records in the group
    - @c sum(field) — sum of numeric values
    - @c avg(field) — average of numeric values
    - @c min(field) — minimum numeric value
    - @c max(field) — maximum numeric value
    - @c first(field) — first value seen for the field
    - @c last(field) — last value seen for the field

    Output name defaults to @c op_field (or just @c count for count()).

    @par Field Paths and Output Names
    Group-by fields and aggregate fields are field paths (@ref AbstractDataProvider::getFieldPath()):
    \c order.id is the key \c id of \c order, and <tt>Unit\\.Price</tt> the key \c Unit.Price.  A group-by field
    is output under its path as it is written (@ref AbstractDataProvider::getFieldPathDisplayName()), as \c order.id
    and \c Unit.Price, and so is the field in the default name of an aggregate (\c sum_Unit.Price).  Each output name
    must be given by one group-by field or one aggregate: two paths written the same way (\c order.id and
    <tt>order\\.id</tt>), a group-by field and an aggregate with its name, or two aggregates with the same name are
    refused when the processor is created.

    Number keys use their round-trip decimal digits, so that values that print alike can form separate
    groups. The sum and average of number values use decimal arithmetic. Minimum and maximum retain the
    selected number. For mixed float and number inputs see @ref DataProvider::DataProvider::floatToNumber()
    "numeric conversion".

    @par Example
    @code{.qore}
    # Group sales by region, computing total and average
    QoreGroupByProcessor proc({
        "group_by": "region",
        "aggregates": "total=sum(amount),orders=count(),avg_amount=avg(amount)",
    });
    @endcode

    @since %DataProvider 3.3
*/
public class QoreGroupByProcessor inherits AbstractDataProvider {
    public {
        #! Provider info
        const hash<DataProviderInfo> ProviderInfo = <DataProviderInfo>{
            "type": "QoreGroupByProcessor",
            "supports_pipeline_processor": True,
            "processor_capabilities": DPC_AGGREGATE,
            "pipeline_processor_options": ConstructorOptions,
        };

        #! Constructor options
        const hash<string, hash<DataProviderOptionInfo>> ConstructorOptions = {
            "group_by": <DataProviderOptionInfo>{
                "display_name": "Group by fields",
                "short_desc": "Field names to group records by",
                "desc": "A list of field names to group records by; "
                    "records with the same values for these fields are grouped together; "
                    "if not provided, all records are aggregated into a single group; "
                    "supports dot-notation for nested fields (e.g. `address.city`)",
                "type": new SoftListDataType(AbstractDataProviderTypeMap."string", True),
                "input_field_names": True,
            },
            "aggregates": <DataProviderOptionInfo>{
                "display_name": "Aggregate expressions",
                "short_desc": "Aggregate expressions to compute per group",
                "desc": "Comma-separated aggregate expressions in the format "
                    "`name=op(field)` or `op(field)`.\n\n"
                    "Supported operations: `count()`, `sum(field)`, `avg(field)`, "
                    "`min(field)`, `max(field)`, `first(field)`, `last(field)`. "
                    "`first` and `last` require `exact=False`. "
                    "`count_values(field)` and `count_distinct(field)` require `exact=True`.\n\n"
                    "Output field name defaults to `op_field` (or `count` for `count()`). "
                    "Example: `total=sum(amount),orders=count(),avg_price=avg(price)`",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "example_value": "total=sum(amount),orders=count(),avg=avg(amount)",
            },
            "null_groups": <DataProviderOptionInfo>{
                "display_name": "Include null groups",
                "short_desc": "Group records with missing or null group-by keys into a single null group",
                "desc": "If `True`, records with missing or `NULL` group-by keys are grouped together with `NULL` "
                    "as the key value instead of being skipped; defaults to `False` (legacy behavior)",
                "type": AbstractDataProviderTypeMap."bool",
                "default_value": False,
            },
            "exact": <DataProviderOptionInfo>{
                "display_name": "Exact query semantics",
                "short_desc": "Use exact decimal query accumulation semantics",
                "desc": "If `True`, uses the shared exact-decimal `DataProviderQueryAccumulator` (exact `number` "
                    "sums, 20-significant-digit half-up averages, `NULL` for empty `sum`/`avg`/`min`/`max`, single "
                    "output row on empty ungrouped input, and `count_values`/`count_distinct` aggregates); defaults "
                    "to `False` (legacy behavior)",
                "type": AbstractDataProviderTypeMap."bool",
                "default_value": False,
            },
        };

        #! Supported aggregate operations
        const hash<string, bool> SupportedOps = {
            "count": True,
            "count_values": True,
            "count_distinct": True,
            "sum": True,
            "avg": True,
            "min": True,
            "max": True,
            "first": True,
            "last": True,
        };
    }

    private {
        #! Parsed group-by field names (empty list = all records in one group)
        list<string> group_by_fields;

        #! The output name of each group-by field: its path as it is written
        list<string> group_by_output_names;

        #! Parsed aggregate specifications
        list<hash<GroupByAggSpec>> agg_specs;

        #! Accumulated group state: string key -> group state hash with keys:
        #! - \c group_values (hash<auto>): the group-by field values for this group
        #! - \c record_count (int): number of records accumulated in this group
        #! - \c agg (hash<auto!>): per-aggregate accumulator state keyed by output name
        hash<string, hash<auto!>> groups;

        #! Preferred shape for the next pipeline flush output
        DataProviderShape pending_output_shape = DataProviderShape::RowRecords;

        #! True if the pending output shape has been set for the current accumulation window
        bool pending_output_shape_set = False;

        #! Native DataFrame aggregate input for simple single-block DataFrameBlock inputs
        *auto pending_dataframe_native_input;

        # the size of that block for the limit of the processor
        transient int pending_native_size = 0;

        # False if no limit was asked for that block: it was kept before the limit was set
        transient bool pending_native_counted = False;

        # counts what a limit has accepted: records, and groups of blocks that are aggregated as a whole
        transient int accepted_records = 0;

        #! Flag indicating if the processor has been configured
        bool configured = False;

        #! A native partial must not coerce a previous number sum or extremum to a float
        bool decimal_state = False;

        #! True when null_groups is enabled (missing and NULL group keys form a single NULL group)
        bool opt_null_groups = False;

        #! True when exact query semantics are enabled (delegates to DataProviderQueryAccumulator)
        bool opt_exact = False;

        #! Output specs for DataProviderQueryAccumulator when opt_exact is True
        *list<hash<DataProviderQueryOutput>> query_output_specs;

        #! Group-by field references for DataProviderQueryAccumulator when opt_exact is True
        *list<hash<DataProviderFieldReference>> query_group_by;

        #! Shared exact accumulator instance when opt_exact is True
        *DataProviderQueryAccumulator query_acc;
    }

    #! Creates the object with no options (for data provider navigation)
    constructor() {
    }

    #! Creates the object with the given options
    constructor(hash<auto> options) {
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        # parse group_by fields
        if (copts.group_by.val()) {
            group_by_fields = AbstractDataProvider::parseFieldList(
                AbstractDataProvider::getFieldListOption(options, copts, "group_by"));
            AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "group_by", group_by_fields);
        } else {
            group_by_fields = ();
        }
        group_by_output_names = map AbstractDataProvider::getFieldPathDisplayName($1), group_by_fields;
        # parse aggregate expressions
        agg_specs = parseAggregates(copts.aggregates);
        AbstractDataProvider::checkFieldPathOption("CONSTRUCTOR-ERROR", "aggregates",
            map $1.field, agg_specs, $1.field);
        QoreGroupByProcessor::checkOutputNames(group_by_fields, agg_specs);

        opt_null_groups = copts.null_groups ?? False;
        opt_exact = copts.exact ?? False;
        if (!opt_exact) {
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if (spec.op == "count_values" || spec.op == "count_distinct") {
                    throw "CONSTRUCTOR-ERROR",
                        sprintf("aggregate operation %y requires exact = True", spec.op);
                }
            }
        } else {
            query_group_by = map <DataProviderFieldReference>{"field": $1}, group_by_fields;
            query_output_specs = ();
            for (int i = 0; i < group_by_fields.size(); ++i) {
                push query_output_specs, <DataProviderQueryOutput>{
                    "name": group_by_output_names[i],
                    "expression": <DataProviderFieldReference>{"field": group_by_fields[i]},
                };
            }
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if (spec.op == "first" || spec.op == "last") {
                    throw "CONSTRUCTOR-ERROR",
                        sprintf("aggregate operation %y is not supported with exact = True", spec.op);
                }
                push query_output_specs, <DataProviderQueryOutput>{
                    "name": spec.output_name,
                    "expression": spec.field ? <DataProviderFieldReference>{"field": spec.field} : NOTHING,
                    "aggregate": cast<enum<DataProviderAggregate>>(spec.op),
                };
            }
            query_acc = new DataProviderQueryAccumulator(query_output_specs, query_group_by, NOTHING, NOTHING,
                !opt_null_groups);
        }
        configured = True;
    }

    #! Returns the name of this data provider
    string getName() {
        return "group-by";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Groups records by one or more field values and computes aggregate functions "
            "(`count`, `sum`, `avg`, `min`, `max`, `first`, `last`) per group; emits one "
            "output record per group on flush";
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Records the shape of accumulated input for shape-preserving pipeline flushes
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

    #! Keeps decimal keys distinct even when their display strings are identical
    private static string groupKey(hash<auto> gv) {
        hash<string, string> numbers;
        foreach string field in (keys gv) {
            auto value = gv{field};
            if (value.typeCode() == NT_NUMBER) {
                numbers{field} = value == 0 ? "0" : value.toStringRoundTrip(True);
            }
        }
        if (!numbers) {
            return sprintf("%y", gv);
        }
        # The separate map distinguishes a number from the string with the same digits.
        return sprintf("n%y%y", gv - (keys numbers), numbers);
    }

    #! Accumulates one numeric input, retaining number values across subsequent blocks
    private hash<auto!> accumulateNumeric(hash<auto!> acc, string op, auto value) {
        auto v = coerceNumeric(value);
        if (!exists v) {
            return acc;
        }
        if (v.typeCode() == NT_NUMBER) {
            decimal_state = True;
        }
        if (op == "sum" || op == "avg") {
            # Match the native block accumulator for floats. Rounding each partial sum as a DPQL
            # expression would make the result depend on the block boundaries.
            acc.sum = acc.sum.typeCode() == NT_NUMBER || v.typeCode() == NT_NUMBER
                ? dp_add(acc.sum, v) : acc.sum + v;
            acc.count = acc.count.toInt() + 1;
        } else if (!acc.initialized || (op == "min" ? dp_lt(v, acc.val) : dp_gt(v, acc.val))) {
            acc.val = v;
            acc.initialized = True;
        }
        return acc;
    }

    #! Accumulates one logical record into the appropriate group
    private accumulateRecord(auto record, bool limited = hasKeepLimit()) {
        if (!configured) {
            throw "PROCESSOR-ERROR", "QoreGroupByProcessor: not configured; provide constructor options";
        }
        if (opt_exact) {
            query_acc.addRecord(record);
            return;
        }
        # build group key and capture group values
        hash<auto> gv;
        foreach string field in (group_by_fields) {
            auto val = AbstractDataProvider::getFieldValue(record, field);
            if (!exists val) {
                if (!opt_null_groups) {
                    # skip records missing any group-by field
                    return;
                }
                val = NULL;
            }
            gv{group_by_output_names[$#]} = val;
        }
        string key = group_by_fields ? groupKey(gv) : "";

        # a limit can refuse each value to be kept: the group is stored only when the whole record is accepted
        hash<auto!> grp = groups{key} ?? newGroup(gv, limited);
        grp.record_count++;
        hash<auto!> agg = grp.agg;

        # update accumulators
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            if (spec.op == "count") {
                continue;
            }
            string agg_key = spec.output_name;
            hash<auto!> acc = agg{agg_key};
            if (spec.op == "first") {
                auto fv = AbstractDataProvider::getFieldValue(record, spec.field);
                if (!acc.set && exists fv) {
                    if (limited) {
                        acc = keepAccumulatorValue(acc, fv);
                    }
                    acc.value = fv;
                    acc.set = True;
                }
            } else if (spec.op == "last") {
                auto fv = AbstractDataProvider::getFieldValue(record, spec.field);
                if (exists fv) {
                    if (limited) {
                        acc = keepAccumulatorValue(acc, fv);
                    }
                    acc.value = fv;
                    acc.set = True;
                }
            } else {
                # numeric operations: sum, avg, min, max
                acc = accumulateNumeric(acc, spec.op, AbstractDataProvider::getFieldValue(record, spec.field));
            }
            agg{agg_key} = acc;
        }

        grp.agg = agg;
        groups{key} = grp;
    }

    # returns a new group, which is not stored yet; a limit is asked for its values
    private hash<auto!> newGroup(*hash<auto> gv, bool limited) {
        if (limited) {
            # there are no group values without group-by fields
            keepValue("group-by", gv ?? {});
        }
        return {
            "group_values": gv,
            "record_count": 0,
            "agg": initAccumulators(),
        };
    }

    # asks the limit for a value to be kept by a "first" or "last" accumulator; the value replaced goes back with it
    private hash<auto!> keepAccumulatorValue(hash<auto!> acc, auto value) {
        int size = keepValue("group-by", value);
        if (exists acc.keep_size) {
            replaceKept(acc.keep_size);
        }
        acc.keep_size = size;
        return acc;
    }

    #! Accumulates a record into the appropriate group
    private *auto processRecordImpl(auto record) {
        if (hasKeepLimit()) {
            addLimitedRecord(record);
            return;
        }
        updatePendingOutputShape(DataProviderShape::RowRecords);
        materializePendingNativeInput();
        accumulateRecord(record, False);
        # accumulation only — never emit during processRecord
        return;
    }

    #! Accumulates hash-of-lists records without converting the whole block to a row list first
    private accumulateHashOfLists(hash<auto> records) {
        bool limited = hasKeepLimit();
        HashListIterator it(records);
        while (it.next()) {
            if (limited) {
                accumulateLimitedRecord(it.getValue());
            } else {
                accumulateRecord(it.getValue(), False);
            }
        }
    }

    #! Returns True if a field can be read from a column block without row materialization
    private bool isColumnBlockField(string field) {
        return AbstractDataProvider::isPlainFieldPath(field);
    }

    #! Returns True if all configured group and aggregate fields can use column-block accumulation
    private bool canUseColumnBlockAccumulator() {
        if (opt_exact || opt_null_groups) {
            return False;
        }
        return (all isColumnBlockField($1), group_by_fields)
            && (all !$1.field || isColumnBlockField($1.field), agg_specs);
    }

    #! Returns the value at a logical row from a list, buffer, or scalar column
    static *auto getColumnBlockValue(auto column, int index) {
        switch (column.typeCode()) {
            case NT_LIST:
            case NT_BUFFER:
                return column[index];
        }
        return column;
    }

    #! Accumulates a hash of list/buffer/scalar columns directly by row index
    private bool accumulateColumnBlock(hash<auto> columns) {
        if (!canUseColumnBlockAccumulator()) {
            return False;
        }

        int row_count = AbstractDataProcessor::shapeRecordCount(columns);
        bool limited = hasKeepLimit();
        on_error if (limited) {
            cancelKeptRecord();
        }
        for (int i = 0; i < row_count; ++i) {
            hash<auto> gv;
            bool skip_row = False;
            foreach string field in (group_by_fields) {
                # a column block field is a plain path, which is its own output name
                auto val = columns.hasKey(field) ? getColumnBlockValue(columns{field}, i) : NOTHING;
                if (!exists val) {
                    # as accumulateRecord(): a row without a value of a group-by field belongs to no group
                    skip_row = True;
                    break;
                }
                gv{field} = val;
            }
            if (skip_row) {
                continue;
            }

            string key = group_by_fields ? groupKey(gv) : "";
            hash<auto!> grp = groups{key} ?? newGroup(gv, limited);
            grp.record_count++;
            hash<auto!> agg = grp.agg;

            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if (spec.op == "count") {
                    continue;
                }
                if (!columns.hasKey(spec.field)) {
                    continue;
                }

                string agg_key = spec.output_name;
                hash<auto!> acc = agg{agg_key};
                auto value = getColumnBlockValue(columns{spec.field}, i);
                # as accumulateRecord(): first and last are the first and the last value the group's rows have
                if (spec.op == "first") {
                    if (!acc.set && exists value) {
                        if (limited) {
                            acc = keepAccumulatorValue(acc, value);
                        }
                        acc.value = value;
                        acc.set = True;
                    }
                } else if (spec.op == "last") {
                    if (exists value) {
                        if (limited) {
                            acc = keepAccumulatorValue(acc, value);
                        }
                        acc.value = value;
                        acc.set = True;
                    }
                } else {
                    acc = accumulateNumeric(acc, spec.op, value);
                }
                agg{agg_key} = acc;
            }

            grp.agg = agg;
            groups{key} = grp;
            if (limited) {
                acceptKeptRecord();
                ++accepted_records;
            }
        }

        return True;
    }

    #! Accumulates a dense ColumnarResult directly by row index
    private bool accumulateColumnarResult(auto records) {
        return accumulateColumnBlock(records.toColumnHash());
    }

    #! Builds one result record per group with computed aggregates
    private *list<auto> buildFlushRows() {
        if (!configured) {
            return;
        }
        if (opt_exact) {
            list<hash<auto>> rv = query_acc.finish();
            return rv ? rv : NOTHING;
        }
        if (!groups) {
            return;
        }

        list<auto> results;
        foreach hash<auto> g in (groups.pairIterator()) {
            hash<auto!> grp = g.value;
            hash<auto!> result = grp.group_values ?? {};
            hash<auto!> agg = grp.agg;
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                string agg_key = spec.output_name;
                if (spec.op == "count") {
                    result{agg_key} = grp.record_count;
                } else if (spec.op == "sum") {
                    result{agg_key} = agg{agg_key}.sum;
                } else if (spec.op == "avg") {
                    int cnt = agg{agg_key}.count.toInt();
                    auto total = agg{agg_key}.sum;
                    result{agg_key} = cnt > 0
                        ? (total.typeCode() == NT_NUMBER ? dp_div(total, cnt) : total / cnt)
                        : 0.0;
                } else if (spec.op == "min" || spec.op == "max") {
                    result{agg_key} = agg{agg_key}.initialized
                        ? agg{agg_key}.val
                        : NOTHING;
                } else if (spec.op == "first" || spec.op == "last") {
                    result{agg_key} = agg{agg_key}.set
                        ? agg{agg_key}.value
                        : NOTHING;
                }
            }
            push results, result;
        }

        return results;
    }

    #! Clears accumulated group and shape state after a flush
    private clearAccumulatedState() {
        remove groups;
        if (opt_exact) {
            query_acc = new DataProviderQueryAccumulator(query_output_specs, query_group_by, NOTHING, NOTHING,
                !opt_null_groups);
        }
        decimal_state = False;
        pending_output_shape = cast<enum<DataProviderShape>>(DataProviderShape::RowRecords);
        pending_output_shape_set = False;
        remove pending_dataframe_native_input;
        pending_native_size = 0;
        releaseAllKept();
    }

    #! Keeps a block for a native aggregation at the flush, if a limit accepts it
    private keepNativeInput(auto df) {
        if (hasKeepLimit()) {
            pending_native_size = keepValue("group-by", df);
            acceptKeptRecord();
            pending_native_counted = True;
        } else {
            pending_native_counted = False;
        }
        pending_dataframe_native_input = df;
    }

    #! Converts deferred native DataFrame input into the regular accumulator before mixed input is processed
    private materializePendingNativeInput() {
        if (!exists pending_dataframe_native_input) {
            return;
        }
        auto input = pending_dataframe_native_input;
        if (!hasKeepLimit()) {
            remove pending_dataframe_native_input;
            accumulateDataFrameBlock(input);
            return;
        }
        # the block stays kept, and counted if it was, until all its groups are accepted
        bool old_decimal_state = decimal_state;
        int old_accepted = accepted_records;
        # the block was accepted before
        on_exit accepted_records = old_accepted;
        {
            on_error {
                remove groups;
                decimal_state = old_decimal_state;
                releaseAllKept(pending_native_counted ? 1 : 0, pending_native_size);
            }
            accumulateDataFrameBlock(input);
        }
        remove pending_dataframe_native_input;
        if (pending_native_counted) {
            replaceKept(pending_native_size);
            pending_native_size = 0;
        }
        acceptKeptRecord();
    }

    #! Builds a native DataFrame aggregate result from deferred single-block input
    private *auto buildPendingNativeResult() {
        if (!exists pending_dataframe_native_input) {
            return;
        }
        *auto result = tryNativeDataFrameAggregate(pending_dataframe_native_input);
        if (exists result) {
            return result;
        }
        materializePendingNativeInput();
        return;
    }

    #! Drop both accumulated groups and any deferred native input
    private discardPendingImpl() {
        clearAccumulatedState();
    }

    #! Emits one record per group with computed aggregates for direct row-record callers
    private *list<auto> flushRecordsImpl() {
        *auto native_result = buildPendingNativeResult();
        if (exists native_result) {
            auto result = native_result;
            clearAccumulatedState();
            return result.toRecords();
        }

        *list<auto> results = buildFlushRows();
        if (!results) {
            return;
        }
        clearAccumulatedState();
        return results;
    }

    #! Emits accumulated results in the negotiated pipeline shape when possible
    private flushImpl(code enqueue) {
        *auto native_result = buildPendingNativeResult();
        if (exists native_result) {
            auto result = native_result;
            DataProviderShape output_shape = pending_output_shape;
            clearAccumulatedState();

            switch (output_shape) {
                case DataProviderShape::DataFrameBlock:
                    enqueue(result);
                    return;
                case DataProviderShape::BufferColumns:
                    enqueue(result.toColumnarResult());
                    return;
                case DataProviderShape::HashOfLists:
                    enqueue(result.toColumnHash());
                    return;
                case DataProviderShape::RowRecords:
                    map enqueue($1), result.toRecords();
                    return;
            }
            map enqueue($1), result.toRecords();
            return;
        }

        *list<auto> results = buildFlushRows();
        if (!results) {
            return;
        }
        DataProviderShape output_shape = pending_output_shape;
        clearAccumulatedState();

        switch (output_shape) {
            case DataProviderShape::DataFrameBlock:
                enqueue(AbstractDataProcessor::getDataFrameClass().newObject(results));
                return;
            case DataProviderShape::BufferColumns:
                enqueue(AbstractDataProcessor::getDataFrameClass().newObject(results).toColumnarResult());
                return;
            case DataProviderShape::HashOfLists:
                enqueue(AbstractDataProcessor::recordsToHashList(results));
                return;
            case DataProviderShape::RowRecords:
                map enqueue($1), results;
                return;
        }
        map enqueue($1), results;
    }

    #! Processes records in hash-of-lists form by accumulating each logical row
    private *hash<auto> processRecordsBulkImpl(hash<auto> records) {
        if (hasKeepLimit()) {
            # with the same effect on the output if a record is refused
            processRecordsShapeImpl(records, DataProviderShape::HashOfLists);
            return;
        }
        updatePendingOutputShape(DataProviderShape::HashOfLists);
        materializePendingNativeInput();
        accumulateHashOfLists(records);
        return;
    }

    #! Processes data in an explicitly negotiated shape
    /** @param records the input records
        @param shape the negotiated input shape

        @return @ref nothing because grouped results are emitted on flush

        @since DataProvider 3.5
    */
    private *auto processRecordsShapeImpl(auto records, DataProviderShape shape) {
        if (hasKeepLimit()) {
            DataProviderShape old_shape = pending_output_shape;
            bool old_shape_set = pending_output_shape_set;
            int old_accepted = accepted_records;
            # a block of which nothing is accepted has no effect on the output
            on_error if (accepted_records == old_accepted) {
                pending_output_shape = cast<enum<DataProviderShape>>(old_shape);
                pending_output_shape_set = old_shape_set;
            }
            addBlock(records, shape);
            return;
        }
        addBlock(records, shape);
    }

    # adds a record if the limit accepts it; a record that is refused has no effect on the output
    private addLimitedRecord(auto record) {
        DataProviderShape old_shape = pending_output_shape;
        bool old_shape_set = pending_output_shape_set;
        on_error {
            pending_output_shape = cast<enum<DataProviderShape>>(old_shape);
            pending_output_shape_set = old_shape_set;
        }
        updatePendingOutputShape(DataProviderShape::RowRecords);
        materializePendingNativeInput();
        accumulateLimitedRecord(record);
    }

    private accumulateLimitedRecord(auto record) {
        on_error cancelKeptRecord();
        accumulateRecord(record, True);
        acceptKeptRecord();
        ++accepted_records;
    }

    private addBlock(auto records, DataProviderShape shape) {
        switch (shape) {
            case DataProviderShape::DataFrameBlock:
                updatePendingOutputShape(DataProviderShape::DataFrameBlock);
                if (!groups.size() && !exists pending_dataframe_native_input && canUseNativeDataFrameAggregate()) {
                    keepNativeInput(records);
                    return;
                }
                materializePendingNativeInput();
                accumulateDataFrameBlock(records);
                return;
            case DataProviderShape::HashOfLists:
                updatePendingOutputShape(DataProviderShape::HashOfLists);
                materializePendingNativeInput();
                if (!accumulateColumnBlock(records)) {
                    accumulateHashOfLists(records);
                }
                return;
            case DataProviderShape::BufferColumns:
                updatePendingOutputShape(DataProviderShape::BufferColumns);
                if (AbstractDataProcessor::isColumnarResult(records)) {
                    if (!groups.size() && !exists pending_dataframe_native_input && canUseNativeDataFrameAggregate()) {
                        auto df = AbstractDataProcessor::columnarResultToDataFrame(records);
                        keepNativeInput(df);
                        return;
                    }
                    materializePendingNativeInput();
                    if (canUseNativePartialAggregate()) {
                        accumulateDataFrameBlock(AbstractDataProcessor::columnarResultToDataFrame(records));
                    } else if (!accumulateColumnarResult(records)) {
                        accumulateHashOfLists(AbstractDataProcessor::recordsToHashList(records.toRows()));
                    }
                } else {
                    materializePendingNativeInput();
                    if (!accumulateColumnBlock(records)) {
                        accumulateHashOfLists(AbstractDataProcessor::bufferColumnsToHashList(records));
                    }
                }
                return;
            case DataProviderShape::RowRecords:
                processRecordImpl(records);
                return;
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("%s cannot process unsupported data shape %s",
            self.className(), AbstractDataProcessor::shapeName(shape));
    }

    #! GroupBy supports bulk API and accumulates each logical row from the block
    private bool supportsBulkApiImpl() {
        return True;
    }

    #! Returns supported input shapes
    /** @since DataProvider 3.5
    */
    private list<DataProviderShape> supportedInputShapesImpl() {
        return (DataProviderShape::DataFrameBlock, DataProviderShape::BufferColumns,
            DataProviderShape::HashOfLists, DataProviderShape::RowRecords);
    }

    #! Returns supported output shapes
    /** Grouped results are emitted on flush.  Pipeline flush preserves a DataFrame or hash-of-lists
        carrier when the current accumulation window used one consistently; direct flushRecords()
        still returns row records for compatibility.

        @since DataProvider 3.5
    */
    private list<DataProviderShape> supportedOutputShapesImpl() {
        return (DataProviderShape::DataFrameBlock, DataProviderShape::BufferColumns,
            DataProviderShape::HashOfLists, DataProviderShape::RowRecords);
    }

    #! Returns True when a field name can be evaluated directly by DataFrame native methods
    private bool isNativeDataFrameField(string field) {
        return AbstractDataProvider::isPlainFieldPath(field);
    }

    #! Returns True if the aggregate set can use the native DataFrame aggregation path
    private bool canUseNativeDataFrameAggregate() {
        foreach string field in (group_by_fields) {
            if (!isNativeDataFrameField(field)) {
                return False;
            }
        }

        hash<auto> output_names;
        foreach string field in (group_by_fields) {
            output_names{field} = True;
        }
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            if (output_names{spec.output_name}) {
                return False;
            }
            output_names{spec.output_name} = True;

            switch (spec.op) {
                case "count":
                    break;
                case "sum":
                case "avg":
                case "min":
                case "max":
                    if (!spec.field || !isNativeDataFrameField(spec.field)) {
                        return False;
                    }
                    break;
                default:
                    return False;
            }
        }
        return True;
    }

    #! Adds or renames one native DataFrame aggregate output column
    private auto addNativeAggregateOutput(*auto result, auto grouped, hash<GroupByAggSpec> spec) {
        if (spec.op == "count") {
            auto counts = grouped.count();
            if (!exists result) {
                result = counts;
                if (spec.output_name != "count") {
                    result.renameColumn("count", spec.output_name);
                }
            } else {
                result.addColumn(spec.output_name, counts.getColumn("count"));
            }
            return result;
        }

        string native_op = spec.op == "avg" ? "mean" : spec.op;
        hash<auto> agg_spec = {spec.field: native_op};
        auto one = grouped.agg(agg_spec);
        if (spec.output_name != spec.field) {
            one.renameColumn(spec.field, spec.output_name);
        }

        if (!exists result) {
            return one;
        }
        result.addColumn(spec.output_name, one.getColumn(spec.output_name));
        return result;
    }

    #! Attempts a native DataFrame group-by aggregate for simple aggregate specs
    private *auto tryNativeDataFrameAggregate(auto records) {
        if (opt_exact || opt_null_groups || !canUseNativeDataFrameAggregate() || inlist("auto", records.dtypes())) {
            return;
        }

        auto grouped = records.groupBy(group_by_fields);
        *auto result;
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            result = addNativeAggregateOutput(result, grouped, spec);
        }
        return result;
    }

    #! The native column types whose values the numeric aggregates of the row path use all of (coerceNumeric())
    const NativeNumericTypes = {
        "int64": True,
        "float64": True,
    };

    #! The column types of group-by fields whose native groups are the groups of the row path
    /** The row path groups records by the text of their group values (\c sprintf("%y")), the native group-by by
        their values: for whole numbers, strings and booleans these are the same groups.  They differ for floats, which
        the text writes with 9 significant digits (1.0000000001 and 1.0000000002 are one group of the row path, two
        native groups) and with their sign (-0.0 and 0.0 are two groups of the row path, one native group); for other
        types, such as dates, the native groups are not known to be those of the row path: a block with a group-by
        field of a type that is not listed here goes through the row path
    */
    const NativeKeyTypes = {
        "int64": True,
        "string": True,
        "bool": True,
    };

    #! The errors of a native aggregate of a block that the row path handles in its own way
    /** A missing column, a column type that an aggregation cannot be applied to, and a NaN value in a min or max
        aggregation, which the row path compares as it does any other value
    */
    const NativeFallbackErrors = {
        "DATAFRAME-COLUMN-ERROR": True,
        "DATAFRAME-ERROR": True,
        "NAN-COMPARE-ERROR": True,
    };

    #! Returns True if every group and aggregate field can be read by the native per-block partial aggregation
    private bool canUseNativePartialAggregate() {
        return (all isNativeDataFrameField($1), group_by_fields)
            && (all !$1.field || isNativeDataFrameField($1.field), agg_specs);
    }

    #! Accumulates one DataFrame block: natively, merging its partial results per group, if possible
    /** The row path is used for a block whose columns the native aggregates cannot handle as the row path does
        (see tryNativePartialAggregate()); the result is the same either way, with the groups in the order of their
        first rows
    */
    private accumulateDataFrameBlock(auto df) {
        *list<hash<auto>> partials = tryNativePartialAggregate(df);
        if (exists partials) {
            mergePartials(partials);
            return;
        }
        accumulateHashOfLists(df.toColumnHash());
    }

    #! Returns the native partial aggregates of a DataFrame block, one hash per group, or NOTHING for the row path
    /** Each partial has the keys \c group_values (the group's values by output name, as the row path makes them),
        \c record_count, and \c agg: per aggregate output name, its partial state in the form of initAccumulators()

        The row path is needed (NOTHING is returned) if a field is not a plain field path, if a column of a
        numeric aggregate is not an \c int64 or \c float64 column (the row path also reads numeric strings and
        skips other values, while the native aggregates compare strings and bools), or if a native aggregation
        raises one of @ref NativeFallbackErrors; nothing is merged before the whole block has been aggregated
    */
    private *list<hash<auto>> tryNativePartialAggregate(auto df) {
        if (decimal_state || !canUseNativePartialAggregate()) {
            return;
        }
        # the type of each column of the block
        hash<string, string> types;
        {
            list<string> names = df.columnNames();
            list<string> dtypes = df.dtypes();
            types = map {names[$#]: $1}, dtypes;
        }
        foreach string field in (group_by_fields) {
            # no rows of the block have a value of the group-by field, or its native groups are not those of the row
            # path
            if (!NativeKeyTypes{types{field}}) {
                return;
            }
        }

        # the native aggregations of each field, with the names of their result columns
        hash<string, softlist<string>> agg_spec;
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            switch (spec.op) {
                case "count":
                    break;
                case "sum":
                case "avg":
                    if (!NativeNumericTypes{types{spec.field}}) {
                        return;
                    }
                    agg_spec{spec.field} += ("sum", "count");
                    break;
                case "min":
                case "max":
                    if (!NativeNumericTypes{types{spec.field}}) {
                        return;
                    }
                    agg_spec{spec.field} += (spec.op, "count");
                    break;
                case "first":
                case "last":
                    if (!types{spec.field}) {
                        return;
                    }
                    agg_spec{spec.field} += (spec.op, "count");
                    break;
            }
        }

        # one of each aggregation per field: its result column is <field>_<op>
        agg_spec = map {$1.key: keys (map {$1: True}, $1.value)}, agg_spec.pairIterator();
        # the fields of the sums and averages, which are summed again with the sums of earlier blocks (see below)
        list<string> sum_fields = keys (map {$1.field: True}, agg_specs, $1.op == "sum" || $1.op == "avg");
        {
            # the native results have a column "count" (the group sizes) and <field>_<op> for each aggregation, next
            # to the group-by columns: a group-by field of one of these names would be read as the other column
            hash<string, bool> result_cols = {"count": True};
            foreach hash<auto> i in (agg_spec.pairIterator()) {
                map result_cols{i.key + "_" + $1} = True, i.value;
            }
            map result_cols{$1 + "_sum"} = True, sum_fields;
            map result_cols{$1 + "_count"} = True, sum_fields;
            foreach string field in (group_by_fields) {
                # a sum of a group-by field cannot be seeded either: its column holds the group's value
                if (result_cols{field} || inlist(field, sum_fields)) {
                    return;
                }
            }
        }

        hash<auto> counts;
        *hash<auto> aggs;
        # the sums of the groups that have values from earlier blocks, by group key and field (see getSeededSums())
        hash<string, hash<string, auto>> totals;
        try {
            auto grouped = df.groupBy(group_by_fields);
            counts = grouped.count().toColumnHash();
            if (agg_spec) {
                aggs = grouped.agg(agg_spec).toColumnHash();
            }
            if (sum_fields && groups) {
                totals = getSeededSums(df, counts, sum_fields);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (NativeFallbackErrors{ex.err}) {
                return;
            }
            rethrow;
        }

        list<hash<auto>> partials;
        int n = counts{group_by_fields[0]}.lsize();
        for (int i = 0; i < n; ++i) {
            hash<auto> gv;
            bool skip = False;
            foreach string field in (group_by_fields) {
                auto val = counts{field}[i];
                if (!exists val) {
                    # as accumulateRecord(): a row without a value of a group-by field belongs to no group
                    skip = True;
                    break;
                }
                gv{group_by_output_names[$#]} = val;
            }
            if (skip) {
                continue;
            }
            *hash<string, auto> group_totals = totals{sprintf("%y", gv)};
            hash<auto!> agg = {};
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if (spec.op == "count") {
                    continue;
                }
                int vcount = getNativeAggValue(aggs, spec.field, "count", i) ?? 0;
                switch (spec.op) {
                    case "sum":
                    case "avg": {
                        if (!vcount) {
                            agg{spec.output_name} = {"sum": 0.0, "count": 0};
                            break;
                        }
                        # the sum of all the group's values so far: the seeded sum if the group has values from
                        # earlier blocks, else the block's
                        auto sum = group_totals && group_totals.hasKey(spec.field)
                            ? group_totals{spec.field}
                            : getNativeAggValue(aggs, spec.field, "sum", i);
                        if (!exists sum) {
                            # a native sum that is NaN (a NaN value, or infinities of both signs) has no value, while
                            # the row path's sum is NaN
                            return;
                        }
                        agg{spec.output_name} = {"sum": sum.toFloat(), "count": vcount};
                        break;
                    }
                    case "min":
                    case "max":
                        agg{spec.output_name} = vcount
                            ? {"initialized": True, "val": getNativeAggValue(aggs, spec.field, spec.op, i).toFloat()}
                            : {"initialized": False};
                        break;
                    case "first":
                    case "last":
                        agg{spec.output_name} = vcount
                            ? {"set": True, "value": getNativeAggValue(aggs, spec.field, spec.op, i)}
                            : {"set": False};
                        break;
                }
            }
            push partials, {"group_values": gv, "record_count": counts."count"[i], "agg": agg};
        }
        return partials;
    }

    #! Returns the sums so far of the groups of a block that have values from earlier blocks
    /** A native sum starts at 0, but the row path adds each value to the sum of the earlier rows, which rounds (and
        overflows) differently: for these groups, the sum and average fields of the block are summed again after a
        seed row per group that holds its sum so far, so that each value is added in the order of the row path

        @return the sums by group key (as mergePartials() makes it) and field, NOTHING for a sum that is NaN; only
        for the groups and fields that have values from earlier blocks

        @throw DATAFRAME-COLUMN-ERROR, DATAFRAME-ERROR see @ref NativeFallbackErrors
    */
    private hash<string, hash<string, auto>> getSeededSums(auto df, hash<auto> counts, list<string> sum_fields) {
        # the seed rows: the group-by values, and the sums so far (NOTHING for a field without values yet)
        hash<string, list<auto>> seed = map {$1: ()}, group_by_fields + sum_fields;
        hash<string, hash<string, bool>> seeded;
        int n = counts{group_by_fields[0]}.lsize();
        for (int i = 0; i < n; ++i) {
            hash<auto> gv;
            bool skip = False;
            foreach string field in (group_by_fields) {
                auto val = counts{field}[i];
                if (!exists val) {
                    skip = True;
                    break;
                }
                gv{group_by_output_names[$#]} = val;
            }
            if (skip) {
                continue;
            }
            string key = sprintf("%y", gv);
            *hash<auto> grp = groups{key};
            if (!grp) {
                continue;
            }
            # the accumulators of the sums and averages of one field see the same values, so they hold the same sum
            hash<string, float> sums;
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if ((spec.op == "sum" || spec.op == "avg") && grp.agg{spec.output_name}.count) {
                    sums{spec.field} = grp.agg{spec.output_name}.sum.toFloat();
                }
            }
            if (!sums) {
                continue;
            }
            # push, as += would add nothing for NOTHING and the elements of a list
            foreach string field in (group_by_fields) {
                push seed{field}, counts{field}[i];
            }
            foreach string field in (sum_fields) {
                push seed{field}, sums{field};
            }
            seeded{key} = map {$1: True}, keys sums;
        }
        if (!seeded) {
            return {};
        }

        # a ColumnarResult block is converted to a DataFrame of this class before it is aggregated natively
        Class cls = AbstractDataProcessor::getDataFrameClass();
        auto seeds = cls.newObject(seed);
        auto all = call_static_method_args(cls.getPathName(), "concat", ((seeds, df.select(group_by_fields
            + sum_fields)),));
        hash<auto> native = all.groupBy(group_by_fields).agg(map {$1: ("sum", "count")}, sum_fields).toColumnHash();

        hash<string, hash<string, auto>> rv;
        n = native{group_by_fields[0]}.lsize();
        for (int i = 0; i < n; ++i) {
            hash<auto> gv;
            bool skip = False;
            foreach string field in (group_by_fields) {
                auto val = native{field}[i];
                if (!exists val) {
                    skip = True;
                    break;
                }
                gv{group_by_output_names[$#]} = val;
            }
            if (skip) {
                continue;
            }
            string key = sprintf("%y", gv);
            if (!seeded{key}) {
                continue;
            }
            rv{key} = map {$1: getNativeAggValue(native, $1, "sum", i)}, keys seeded{key};
        }
        return rv;
    }

    #! Returns the value of one native aggregation of a field for a group
    /** The result column of an aggregation of a field with more than one aggregation is
        <tt>&lt;field&gt;_&lt;op&gt;</tt>
    */
    private static auto getNativeAggValue(*hash<auto> aggs, string field, string op, int i) {
        string col = field + "_" + op;
        return aggs.hasKey(col) ? aggs{col}[i] : aggs{field}[i];
    }

    #! Merges the partial aggregates of a block into the accumulated groups, as accumulateRecord() does row by row
    private mergePartials(list<hash<auto>> partials) {
        bool limited = hasKeepLimit();
        on_error if (limited) {
            cancelKeptRecord();
        }
        foreach hash<auto> part in (partials) {
            string key = group_by_fields ? sprintf("%y", part.group_values) : "";
            hash<auto!> grp = groups{key} ?? newGroup(part.group_values, limited);
            grp.record_count += part.record_count;
            hash<auto!> agg = grp.agg;
            foreach hash<GroupByAggSpec> spec in (agg_specs) {
                if (spec.op == "count") {
                    continue;
                }
                hash<auto!> acc = agg{spec.output_name};
                hash<auto> p = part.agg{spec.output_name};
                switch (spec.op) {
                    case "sum":
                    case "avg":
                        # the partial sum is the group's whole sum so far (see getSeededSums())
                        if (p.count) {
                            acc.sum = p.sum;
                            acc.count = acc.count.toInt() + p.count;
                        }
                        break;
                    case "min":
                        if (p.initialized && (!acc.initialized || p.val < acc.val.toFloat())) {
                            acc.val = p.val;
                            acc.initialized = True;
                        }
                        break;
                    case "max":
                        if (p.initialized && (!acc.initialized || p.val > acc.val.toFloat())) {
                            acc.val = p.val;
                            acc.initialized = True;
                        }
                        break;
                    case "first":
                        if (p.set && !acc.set) {
                            if (limited) {
                                acc = keepAccumulatorValue(acc, p.value);
                            }
                            acc.value = p.value;
                            acc.set = True;
                        }
                        break;
                    case "last":
                        if (p.set) {
                            if (limited) {
                                acc = keepAccumulatorValue(acc, p.value);
                            }
                            acc.value = p.value;
                            acc.set = True;
                        }
                        break;
                }
                agg{spec.output_name} = acc;
            }
            grp.agg = agg;
            groups{key} = grp;
            if (limited) {
                acceptKeptRecord();
                ++accepted_records;
            }
        }
    }

    #! Returns the processor capability bitfield
    private int getProcessorCapabilitiesImpl() {
        return DPC_AGGREGATE;
    }

    #! Returns NOTHING because the output schema is dynamic
    /** The output type depends on the configured group_by fields and aggregate expressions,
        so it cannot be determined statically. Downstream processors will not receive type
        information from this processor.
    */
    private *AbstractDataProviderType getPipelineProcessorOutputTypeImpl() {
        return NOTHING;
    }

    #! Initializes accumulator state for a new group
    private hash<auto!> initAccumulators() {
        hash<auto!> agg = {};
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            if (spec.op == "count") {
                # count uses group record_count directly
                continue;
            } else if (spec.op == "sum" || spec.op == "avg") {
                agg{spec.output_name} = {"sum": 0.0, "count": 0};
            } else if (spec.op == "min" || spec.op == "max") {
                agg{spec.output_name} = {"initialized": False};
            } else if (spec.op == "first" || spec.op == "last") {
                agg{spec.output_name} = {"set": False};
            }
        }
        return agg;
    }

    #! Keeps numbers, converts other numeric inputs to floats and skips nonnumeric inputs
    static auto coerceNumeric(auto value) {
        int tc = value.typeCode();
        if (tc == NT_NUMBER) {
            return value;
        }
        if (tc == NT_INT || tc == NT_FLOAT) {
            return value.toFloat();
        }
        if (tc == NT_STRING && regex(value, "^-?\\d+(\\.\\d+)?([eE][+-]?\\d+)?$")) {
            return value.toFloat();
        }
        return NOTHING;
    }

    #! Parses comma-separated aggregate expressions
    /** @param agg_str aggregate expression string
        @return list of parsed aggregate specs: {output_name, op, *field}
    */
    static list<hash<GroupByAggSpec>> parseAggregates(string agg_str) {
        list<hash<GroupByAggSpec>> result;
        list<string> specs = agg_str.split(",");
        foreach string spec in (specs) {
            spec = trim(spec);
            if (!spec.val()) {
                continue;
            }
            push result, parseOneAggregate(spec);
        }
        if (!result) {
            throw "CONSTRUCTOR-ERROR", "no valid aggregate expressions found in 'aggregates' option";
        }
        return result;
    }

    #! Parses a single aggregate expression like "name=op(field)" or "op(field)"
    static hash<GroupByAggSpec> parseOneAggregate(string spec) {
        int open_paren = spec.find("(");
        int close_paren = spec.find(")");
        if (open_paren < 0 || close_paren < 0 || close_paren <= open_paren) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("invalid aggregate expression %y; expected format: 'name=op(field)' or 'op(field)'", spec);
        }

        # check for name= prefix before the opening paren
        *string output_name;
        string before_paren = spec.substr(0, open_paren);
        int eq_pos = before_paren.find("=");
        string op;
        if (eq_pos >= 0) {
            output_name = trim(before_paren.substr(0, eq_pos));
            op = trim(before_paren.substr(eq_pos + 1));
            if (!output_name.val()) {
                throw "CONSTRUCTOR-ERROR",
                    sprintf("empty output name in aggregate expression %y", spec);
            }
        } else {
            op = trim(before_paren);
        }

        # extract field name from between parens
        *string field = trim(spec.substr(open_paren + 1, close_paren - open_paren - 1));
        if (!field.val()) {
            field = NOTHING;
        }

        # validate operation
        if (!SupportedOps.hasKey(op)) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("unknown aggregate operation %y in expression %y; "
                    "supported: count, sum, avg, min, max, first, last", op, spec);
        }

        # validate field requirement
        if (op != "count" && !field) {
            throw "CONSTRUCTOR-ERROR",
                sprintf("aggregate operation %y requires a field name in expression %y", op, spec);
        }

        # determine default output name
        if (!output_name) {
            # the field as it is written
            output_name = field ? op + "_" + AbstractDataProvider::getFieldPathDisplayName(field) : op;
        }

        return <GroupByAggSpec>{
            "output_name": output_name,
            "op": op,
            "field": field,
        };
    }

    #! Checks that each group-by field and each aggregate has an output name of its own
    /** A group-by field is output under its path as it is written
        (@ref AbstractDataProvider::getFieldPathDisplayName()), so two different paths can give the same name
        (\c order.id and <tt>order\\.id</tt>); an aggregate is output under its name.  The same group-by field given
        twice is one field; the same aggregate given twice would be accumulated twice, so it is refused.

        @param group_by_fields the group-by field paths
        @param agg_specs the aggregates

        @throw CONSTRUCTOR-ERROR two group-by fields, a group-by field and an aggregate, or two aggregates give the same
        output name; the message names both
    */
    static checkOutputNames(list<string> group_by_fields, list<hash<GroupByAggSpec>> agg_specs) {
        # output name -> the group-by field path that gives it
        hash<string, string> fields;
        foreach string field in (group_by_fields) {
            string name = AbstractDataProvider::getFieldPathDisplayName(field);
            if (exists fields{name} && fields{name} != field) {
                # the paths are given as they are written
                throw "CONSTRUCTOR-ERROR", sprintf("the group-by fields \"%s\" and \"%s\" both give the output field "
                    "\"%s\"; group by only one of them, or rename one of them before grouping", fields{name}, field,
                    name);
            }
            fields{name} = field;
        }
        # output name -> the aggregate that gives it
        hash<string, string> aggs;
        foreach hash<GroupByAggSpec> spec in (agg_specs) {
            string agg = sprintf("%s(%s)", spec.op, spec.field ?? "");
            if (exists fields{spec.output_name}) {
                throw "CONSTRUCTOR-ERROR", sprintf("the group-by field \"%s\" and the aggregate \"%s\" both give the "
                    "output field \"%s\"; give the aggregate another name with `name=op(field)`",
                    fields{spec.output_name}, agg, spec.output_name);
            }
            if (exists aggs{spec.output_name}) {
                throw "CONSTRUCTOR-ERROR", sprintf("the aggregates \"%s\" and \"%s\" both give the output field "
                    "\"%s\"; give one of them another name with `name=op(field)`", aggs{spec.output_name}, agg,
                    spec.output_name);
            }
            aggs{spec.output_name} = agg;
        }
    }
}
}
