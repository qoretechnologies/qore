# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataFrameDataProvider class definition

/* DataFrameDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProviderDataFrame module
public namespace DataProviderDataFrame {

#! Data provider wrapping a DataFrame for record-oriented access
/** Wraps a \c DataFrame object as a DataProvider,
    enabling DataFrames to be used in data pipelines and integrated with
    other DataProvider-based systems.

    @par Example
    @code{.py}
    %requires DataProviderDataFrame

    DataFrame::DataFrame df(
        ({"name": "Alice", "age": 30},
         {"name": "Bob",   "age": 25}));

    DataFrameDataProvider prov(df);
    auto i = prov.searchRecords({"age": {">=": 30}});
    while (i.next()) {
        printf("%y\n", i.getValue());
    }
    @endcode
*/
public class DataFrameDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "dataframe",
            "desc": "DataFrame data provider — wraps a columnar DataFrame as a "
                "record-oriented data source for pipeline integration",
            "type": "DataFrameDataProvider",
            "has_record": True,
            "supports_read": True,
            "supports_bulk_read": True,
            "bulk_read_shapes": (DataProviderShape::DataFrameBlock, DataProviderShape::HashOfLists),
            "supports_search_expressions": True,
            "expressions": DataProviderGenericExpressions,
            "supports_create": False,
        };
    }

    private {
        #! The wrapped DataFrame
        DataFrame::DataFrame dataframe;

        #! The generic search operator of each old-style DataFrame filter operator
        const LegacyFilterOperatorMap = {
            DP_SEARCH_OP_EQ: DP_SEARCH_OP_EQ,
            DP_SEARCH_OP_NE: DP_SEARCH_OP_NE,
            DP_SEARCH_OP_GT: DP_SEARCH_OP_GT,
            DP_SEARCH_OP_GE: DP_SEARCH_OP_GE,
            DP_SEARCH_OP_LT: DP_SEARCH_OP_LT,
            DP_SEARCH_OP_LE: DP_SEARCH_OP_LE,
            "contains": DP_OP_CONTAINS,
            "startswith": DP_OP_STARTS_WITH,
            "endswith": DP_OP_ENDS_WITH,
            "is_null": DP_OP_IS_NULL,
            "not_null": DP_OP_IS_NOT_NULL,
        };
    }

    #! Creates the provider from a DataFrame
    constructor(DataFrame::DataFrame df) {
        dataframe = df;
    }

    #! Creates the provider from a list of records
    constructor(list<auto> records) {
        dataframe = new DataFrame::DataFrame(records);
    }

    #! Returns the provider name
    string getName() {
        return "dataframe";
    }

    #! Returns the provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! The conditions of searches are evaluated here, with the generic expressions
    private bool evaluatesSearchConditions() {
        return True;
    }

    #! Returns the record type based on DataFrame column schema
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        hash<string, AbstractDataField> fields;
        list<string> names = dataframe.columnNames();
        list<string> types = dataframe.dtypes();
        for (int i = 0; i < names.size(); ++i) {
            AbstractDataProviderType dt;
            switch (types[i]) {
                case "int64":
                    dt = AbstractDataProviderTypeMap."int";
                    break;
                case "float64":
                    dt = AbstractDataProviderTypeMap."float";
                    break;
                case "bool":
                    dt = AbstractDataProviderTypeMap."bool";
                    break;
                case "date":
                    dt = AbstractDataProviderTypeMap."date";
                    break;
                default:
                    dt = AbstractDataProviderTypeMap."string";
                    break;
            }
            fields{names[i]} = new QoreDataField(names[i], "", dt);
        }
        return fields;
    }

    #! Returns an iterator over records matching the optional where condition
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(
            *hash<auto> where_cond, *hash<auto> search_options) {
        return new DataFrameRecordIterator(applyWhere(dataframe, where_cond), NOTHING);
    }

    #! Returns a bulk interface over records matching the optional where condition
    private AbstractDataProviderBulkRecordInterface searchRecordsBulkImpl(int block_size = 1000,
            *hash<auto> where_cond, *hash<auto> search_options) {
        return new DataFrameBulkRecordInterface(block_size, DataFrameDataProvider::applyWhere(dataframe, where_cond),
            search_options, getRecordTypeImpl(search_options));
    }

    #! Returns the underlying DataFrame
    DataFrame::DataFrame getDataFrame() {
        return dataframe;
    }

    #! Applies simple DataProvider where conditions to a DataFrame
    /** Where conditions use hash format: \c {"column": value} for equality or
        \c {"column": {"op": value}} for comparison operators.  A
        \c hash<DataProviderExpression> value, including one produced from DPQL by
        @ref DataProvider::DataProvider::parseDpqlExpression(), is applied through the shared columnar filter engine.

        @since DataProviderDataFrame 1.0
    */
    static DataFrame::DataFrame applyWhere(DataFrame::DataFrame df, *hash<auto> where_cond) {
        DataFrame::DataFrame filtered = df;
        if (where_cond) {
            if (where_cond instanceof hash<DataProviderExpression>) {
                hash<DataProviderExpression> expr = AbstractDataProvider::prepareExpression(
                    cast<hash<DataProviderExpression>>(where_cond));
                *DataFrame::DataFrame legacy_filtered = tryApplyLegacyHashComparisonExpression(df, expr);
                if (legacy_filtered) {
                    return legacy_filtered;
                }
                return DataProvider::ColumnarExpressionFilter::filterDataFrame(df, expr);
            }
            HashIterator hi(where_cond);
            while (hi.next()) {
                string col = hi.getKey();
                auto val = hi.getValue();
                if (val.typeCode() == NT_HASH) {
                    # {"col": {">": 30}} style
                    HashIterator oi(val);
                    while (oi.next()) {
                        filtered = filtered.filter(col, oi.getKey(), oi.getValue());
                    }
                } else {
                    # {"col": value} — equality
                    filtered = filtered.filter(col, "==", val);
                }
            }
        }
        return filtered;
    }

    #! Applies old-style provider comparison hashes after base-class normalization, if possible
    private static *DataFrame::DataFrame tryApplyLegacyHashComparisonExpression(DataFrame::DataFrame df,
            hash<DataProviderExpression> expr) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_OP_AND) {
            DataFrame::DataFrame filtered = df;
            foreach auto arg in (expr.args) {
                if (!(arg instanceof hash<DataProviderExpression>)) {
                    return;
                }
                *DataFrame::DataFrame next = tryApplyLegacyHashComparisonExpression(filtered, arg);
                filtered = next ?? DataProvider::ColumnarExpressionFilter::filterDataFrame(filtered, arg);
            }
            return filtered;
        }

        if (op != DP_SEARCH_OP_EQ || expr.args.size() != 2
                || !(expr.args[0] instanceof hash<DataProviderFieldReference>)) {
            return;
        }

        auto value = expr.args[1];
        if (value.typeCode() != NT_HASH || value.hasKey("exp") || value.hasKey("field")) {
            return;
        }

        list<string> ops = keys value;
        foreach string filter_op in (ops) {
            if (!isLegacyDataFrameFilterOperator(filter_op)) {
                return;
            }
        }

        # the field is a field path: one key is a column, which the DataFrame filters itself; any other path is read
        # by the expression filter, which is given each comparison of the hash as its generic search operator, as
        # it would compare the hash itself as a value and match no record
        hash<DataProviderFieldReference> ref = cast<hash<DataProviderFieldReference>>(expr.args[0]);
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        DataFrame::DataFrame filtered = df;
        foreach string filter_op in (ops) {
            if (path.size() == 1) {
                filtered = filtered.filter(path[0], filter_op, value{filter_op});
                continue;
            }
            string generic_op = LegacyFilterOperatorMap{filter_op};
            # "is_null" and "not_null" take no value
            list<auto> args = (generic_op == DP_OP_IS_NULL || generic_op == DP_OP_IS_NOT_NULL)
                ? (ref,)
                : (ref, value{filter_op});
            filtered = DataProvider::ColumnarExpressionFilter::filterDataFrame(filtered, <DataProviderExpression>{
                "exp": generic_op,
                "args": args,
            });
        }
        return filtered;
    }

    #! Returns True if the operator key is an old-style DataFrame filter operator
    private static bool isLegacyDataFrameFilterOperator(string op) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case "contains":
            case "startswith":
            case "endswith":
            case "is_null":
            case "not_null":
                return True;
        }
        return False;
    }
}

#! Iterator over DataFrame records with optional filtering
public class DataFrameRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator<hash<auto>> {
    private {
        #! The records as a list
        list<hash<auto>> records;

        #! Current position (-1 = before first)
        int pos = -1;
    }

    #! Creates the iterator from a DataFrame with optional where conditions
    /** Where conditions use hash format: \c {"column": value} for equality or
        \c {"column": {"op": value}} for comparison operators.
    */
    constructor(DataFrame::DataFrame df, *hash<auto> where_cond) {
        DataFrame::DataFrame filtered = DataFrameDataProvider::applyWhere(df, where_cond);
        records = filtered.toRecords();
    }

    #! Returns True if the iterator is valid
    bool valid() {
        return pos >= 0 && pos < records.size();
    }

    #! Moves to the next record
    private bool nextImpl() {
        return (++pos < records.size());
    }

    #! Returns the current record value
    hash<auto> getValue() {
        return records[pos];
    }
}

#! Bulk iterator over DataFrame records using DataFrame column blocks
public class DataFrameBulkRecordInterface inherits DataProvider::AbstractDataProviderBulkRecordInterface {
    private {
        #! DataFrame being iterated
        DataFrame::DataFrame dataframe;

        #! Current row offset
        int pos = 0;

        #! Record type metadata
        *hash<string, AbstractDataField> record_type;
    }

    #! Creates the bulk iterator
    constructor(int block_size, DataFrame::DataFrame df, *hash<auto> search_options,
            *hash<string, AbstractDataField> record_type)
            : AbstractDataProviderBulkRecordInterface(block_size, search_options.requires_result,
                search_options.max_records, search_options.limit) {
        dataframe = df;
        self.record_type = record_type;
    }

    #! Returns the record description, if available
    *hash<string, AbstractDataField> getRecordType() {
        return record_type;
    }

    #! Returns the native pipeline shape produced by this iterator
    private DataProviderShape getValueShapeImpl() {
        return DataProviderShape::DataFrameBlock;
    }

    #! Returns the next DataFrame block in native shape
    private *auto getShapedValueImpl() {
        return getDataFrameBlock();
    }

    #! Returns the next DataFrame block as hash-of-lists for compatibility callers
    private *hash<auto> getValueImpl() {
        *DataFrame::DataFrame block = getDataFrameBlock();
        if (!block) {
            return;
        }
        return block.toColumnHash();
    }

    #! Returns the next DataFrame block
    private *DataFrame::DataFrame getDataFrameBlock() {
        int total = dataframe.numRows();
        if (pos >= total) {
            return;
        }

        int end = pos + getBlockSize();
        if (end > total) {
            end = total;
        }
        DataFrame::DataFrame block = dataframe.slice(pos, end);
        pos = end;
        return block;
    }
}

}
