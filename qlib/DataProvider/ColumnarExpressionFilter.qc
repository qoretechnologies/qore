# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ColumnarExpressionFilter class definition

/* ColumnarExpressionFilter.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! One argument of an expression, with the answers to the questions on it
/** An expression is filtered by column or by record depending on what its arguments are, and what an argument is
    depends on its own arguments.  Each question is asked once for an argument, when its answer is first needed, and the
    answer is kept here.
*/
class ColumnarArgument {
    public {
        #! The argument
        auto arg;

        #! Is it a value that does not depend on the record?  @ref nothing before the question is answered
        *bool scalar;

        #! Is it a value that can be evaluated column-wise?  @ref nothing before the question is answered
        *bool vector_value;

        #! Is it a condition that can be evaluated column-wise?  @ref nothing before the question is answered
        *bool vector_predicate;
    }

    private {
        #! The arguments of the expression, if they have been asked for
        *list<ColumnarArgument> args;
    }

    #! Creates the object for the given argument or expression
    constructor(auto arg) {
        self.arg = arg;
    }

    #! Returns the arguments of the expression
    list<ColumnarArgument> getArgs() {
        if (!exists args) {
            list<ColumnarArgument> l();
            foreach auto sub_arg in (arg.args) {
                push l, new ColumnarArgument(sub_arg);
            }
            args = l;
        }
        return args;
    }
}

#! The columns of a block that have a row without a value
/** Each column is asked once for a filter, when its answer is first needed, and the answer is kept here.  The type of a
    buffer of a ColumnarResult tells if it can have missing values; the values of any other column are looked at.
*/
class ColumnarMissingValues {
    private:internal {
        #! The DataFrame or ColumnarResult block
        auto block;

        #! The number of rows of the block
        int rows;

        #! The answers for the columns that have been asked for
        hash<string, bool> answers();
    }

    #! Creates the object for the given block
    constructor(auto block) {
        self.block = block;
        rows = block.numRows();
    }

    #! Returns @ref True if the column has a row without a value
    bool has(string field) {
        if (!answers.hasKey(field)) {
            answers{field} = ask(field);
        }
        return answers{field};
    }

    #! Uses a filtered block for the columns with missing values, as the rows without a value can have been removed
    /** @param filtered the block with the remaining rows; it cannot have a missing value in any other column

        @return @ref True if rows have been removed, so that a column can have another answer than before
    */
    bool update(auto filtered) {
        if (filtered.numRows() == rows) {
            return False;
        }
        block = filtered;
        rows = filtered.numRows();
        foreach string field in (keys answers) {
            if (answers{field}) {
                remove answers{field};
            }
        }
        return True;
    }

    #! Finds out if the column has a row without a value
    private:internal bool ask(string field) {
        if (!AbstractDataProcessor::isColumnarResult(block)) {
            return block.hasMissingValue(field);
        }
        auto column = block.getColumn(field);
        if (column.typeCode() == NT_BUFFER && !column.fullType().equalPartial("buffer<*")) {
            return False;
        }
        return block.nullMask(field).sum() > 0;
    }
}

#! Shared DPQL/DataProviderExpression filter engine for columnar data
/** Applies @ref DataProviderExpression "DataProviderExpression" trees to DataFrame and
    @ref Qore::SQL::ColumnarResult "ColumnarResult" blocks.  Common predicates are compiled to DataFrame row masks
    or dense \c buffer<bool> masks; unsupported but valid expressions fall back to row evaluation so callers keep
    DPQL correctness even when a predicate cannot be vectorized yet.

    A condition on a missing value is unknown, as in @ref AbstractDataProvider::evalGenericCondition(), and a row for
    which the condition is unknown is not in the result.  If a column of the condition has missing values, comparisons
    of a column with constant values, and \c and, \c or and \c not over them, use masks; other conditions are
    evaluated for each row.  A field that is not a column of the block is an error.

    A column of numbers is much cheaper to filter by a number than a column of texts, as each text has to be converted.

    @since DataProvider 3.5
*/
public class ColumnarExpressionFilter {
    private:internal {
        #! A float holds each integer below this one
        const MaxFloatInt = 9007199254740992;

        #! The number of texts that are checked together (see getShortNumbers())
        const TextCheckSize = 1000;

        #! What texts are joined with for the check; UTF-8, as the texts are converted to the encoding of the separator
        const TextSeparator = binary_to_string(<0a>, "UTF-8");

        #! Operations that can have no value even if all their arguments have one, and the one that needs no column
        const MissingResultOps = {
            DP_OP_LIST_CONTAINS: True,
            DP_OP_LIST_CONTAINS_ANY: True,
            DP_OP_EXISTS: True,
            DP_FUNC_NULLIF: True,
            DP_FUNC_INDEX: True,
            DP_FUNC_SLICE: True,
            DP_FUNC_KEY: True,
        };

        #! Comparisons of a column with constant values that use a mask if the column has missing values
        const KnownMaskOps = {
            DP_SEARCH_OP_EQ: True,
            DP_SEARCH_OP_NE: True,
            DP_SEARCH_OP_LT: True,
            DP_SEARCH_OP_LE: True,
            DP_SEARCH_OP_GT: True,
            DP_SEARCH_OP_GE: True,
            DP_SEARCH_OP_BETWEEN: True,
            DP_OP_RANGE: True,
            DP_SEARCH_OP_IN: True,
            DP_OP_NOT_IN: True,
            DP_OP_CONTAINS: True,
            DP_OP_CONTAINS_ANY: True,
            DP_OP_STARTS_WITH: True,
            DP_OP_ENDS_WITH: True,
            DP_OP_LIKE: True,
            DP_OP_REGEX_MATCH: True,
            DP_OP_REGEX_NMATCH: True,
        };
    }

    #! Filters a DataFrame block by an expression
    /** @param df the DataFrame block to filter
        @param expr prepared or unprepared filter expression

        @return a filtered DataFrame block

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.5
    */
    static auto filterDataFrame(auto df, hash<DataProviderExpression> expr) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", expr);
        return filterDataFrameCondition(df, expr, new ColumnarMissingValues(df));
    }

    #! Filters a ColumnarResult block by an expression
    /** @param records the ColumnarResult block to filter
        @param expr prepared or unprepared filter expression

        @return a filtered ColumnarResult block

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)

        @since DataProvider 3.5
    */
    static auto filterBufferColumns(auto records, hash<DataProviderExpression> expr) {
        DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", expr);
        ColumnarMissingValues columns(records);
        *auto mask;
        try {
            mask = buildValueMask(records, expr, columns, True);
        } catch (hash<ExceptionInfo> ex) {
            if (!isDecidedByRecord(columns, expr, ex.err)) {
                rethrow;
            }
        }
        if (exists mask) {
            return records.filter(mask);
        }
        # if no part can have no value, the mask was asked for above, and there is none
        bool missing = hasMissingValue(columns, expr);
        if (missing) {
            mask = buildKnownMask(records, expr, columns);
            if (exists mask) {
                return records.filter(mask);
            }
        }

        # rows are evaluated with the values of the columns; a buffer of dates has integers
        auto df = AbstractDataProcessor::getDataFrameClass().newObject(missing
            ? records.toMaterializedColumnHash()
            : records.toColumnHash());
        return (missing
            ? filterWithMissingValues(df, expr, columns)
            : filterDataFrameExpression(df, expr)).toColumnarResult();
    }

    #! Filters a DataFrame block by one condition of a filter
    private static auto filterDataFrameCondition(auto df, hash<DataProviderExpression> expr,
            ColumnarMissingValues columns) {
        *auto mask;
        try {
            mask = buildValueMask(df, expr, columns, False);
        } catch (hash<ExceptionInfo> ex) {
            if (!isDecidedByRecord(columns, expr, ex.err)) {
                rethrow;
            }
        }
        if (exists mask) {
            return df.filter(mask);
        }
        return hasMissingValue(columns, expr)
            ? filterWithMissingValues(df, expr, columns)
            : filterDataFrameWithoutMask(df, expr);
    }

    #! Builds the mask of an expression if no part of it can have no value for a row of the block
    /** Most conditions compare a column with a constant.  Such a comparison knows both, so they are looked at here;
        any other condition is asked on its own just before its mask is made.

        @param block the DataFrame or ColumnarResult block
        @param expr the expression
        @param columns the columns with missing values
        @param columnar @ref True if the block is a ColumnarResult

        @return the mask, or @ref nothing if a part can have no value or has no mask
    */
    private static *auto buildValueMask(auto block, hash<DataProviderExpression> expr,
            ColumnarMissingValues columns, bool columnar) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        switch (op) {
            case DP_OP_AND:
            case DP_OP_OR: {
                *auto combined;
                foreach auto arg in (expr.args) {
                    if (!(arg instanceof hash<DataProviderExpression>)) {
                        return;
                    }
                    *auto mask = buildValueMask(block, arg, columns, columnar);
                    if (!exists mask) {
                        return;
                    }
                    if (!exists combined) {
                        combined = mask;
                    } else if (columnar) {
                        combined = block.combineMasks(combined, mask, op);
                    } else {
                        combined = op == DP_OP_AND ? combined.intersect(mask) : combined.unionWith(mask);
                    }
                }
                return combined;
            }

            case DP_SEARCH_OP_NOT: {
                if (expr.args.size() != 1 || !(expr.args[0] instanceof hash<DataProviderExpression>)) {
                    return;
                }
                *auto mask = buildValueMask(block, expr.args[0], columns, columnar);
                if (!exists mask) {
                    return;
                }
                return columnar ? block.invertMask(mask) : mask.invert();
            }

            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                break;

            default:
                return buildCompleteMask(block, expr, columns, columnar);
        }

        if (expr.args.size() != 2) {
            return buildCompleteMask(block, expr, columns, columnar);
        }
        auto ref = expr.args[0];
        auto value = expr.args[1];
        if (value instanceof hash<DataProviderFieldReference>) {
            ref = value;
            value = expr.args[0];
            op = invertComparisonOperator(op);
        }
        switch (value.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_LIST:
            case NT_HASH:
                return buildCompleteMask(block, expr, columns, columnar);
        }
        if (!isTopLevelFieldReference(ref)) {
            return buildCompleteMask(block, expr, columns, columnar);
        }
        if (columns.has(ref.field)) {
            return;
        }
        return columnar
            ? buildBufferComparisonMask(block, ref.field, op, value)
            : buildDataFrameComparisonMask(block, ref.field, op, value);
    }

    #! Returns @ref True if an error raised while a mask was made does not count, as each record is asked instead
    /** If a part of the expression can have no value, the evaluation of each record decides: it takes the parts in
        their order, and does not reach one that raises an error if an earlier one already gives the result.  An error
        that ended the work of the thread, or a lack of memory, always counts.

        @param columns the columns with missing values
        @param expr the expression
        @param err the code of the error; code of an application can throw one that is not a string
    */
    private static bool isDecidedByRecord(ColumnarMissingValues columns, hash<DataProviderExpression> expr,
            auto err) {
        if (err.typeCode() == NT_STRING && (AbstractDataProviderType::isCheckEnded(err) || err == "OUT-OF-MEMORY"
            || err == "MEMORY-ALLOCATION-ERROR")) {
            return False;
        }
        return hasMissingValue(columns, expr);
    }

    #! Builds the mask of one condition if no part of it can have no value for a row of the block
    private static *auto buildCompleteMask(auto block, hash<DataProviderExpression> expr,
            ColumnarMissingValues columns, bool columnar) {
        if (hasMissingValue(columns, expr)) {
            return;
        }
        return columnar ? buildBufferMask(block, expr) : buildDataFrameMask(block, expr);
    }

    #! Returns @ref True if a part of the expression can have no value for a row of the block
    private static bool hasMissingValue(ColumnarMissingValues columns, auto arg) {
        if (isTopLevelFieldReference(arg)) {
            return columns.has(arg.field);
        }
        if (arg instanceof hash<DataProviderExpression>) {
            if (MissingResultOps{OperatorAliasMap{arg.exp} ?? arg.exp}) {
                return True;
            }
            foreach auto sub_arg in (arg.args) {
                switch (sub_arg.typeCode()) {
                    # the fields of an argument that is evaluated for each item of a list are not columns
                    case NT_NOTHING:
                    case NT_NULL:
                    case NT_LIST:
                    case NT_HASH:
                        if (!DpqlParser::isItemScopedArg(arg, $#) && hasMissingValue(columns, sub_arg)) {
                            return True;
                        }
                }
            }
            return False;
        }
        if (arg instanceof hash<DataProviderFieldReference>) {
            return True;
        }
        return hasMissingConstant(arg);
    }

    #! Returns @ref True if a constant argument has no value, or is a list with an element without a value
    private static bool hasMissingConstant(auto arg) {
        auto value = unwrapComparisonValue(arg);
        return value.typeCode() == NT_LIST ? (any dp_is_missing($1), value) : dp_is_missing(value);
    }

    #! Filters a DataFrame block for which a part of the expression has no value in some rows
    private static auto filterWithMissingValues(auto df, hash<DataProviderExpression> expr,
            ColumnarMissingValues columns) {
        *auto mask = buildKnownMask(df, expr, columns);
        if (exists mask) {
            return df.filter(mask);
        }
        if (isConjunction(expr)) {
            auto filtered = df;
            foreach hash<DataProviderExpression> condition in (getConditions(expr)) {
                filtered = filterDataFrameCondition(filtered, condition, columns);
            }
            return filtered;
        }
        # the evaluation by rows is much slower than looking at the columns again, if an earlier condition removed rows
        if (columns.update(df)) {
            return filterDataFrameCondition(df, expr, columns);
        }
        return filterDataFrameViaRows(df, expr);
    }

    #! Returns @ref True if the expression is an "and" of expressions
    private static bool isConjunction(hash<DataProviderExpression> expr) {
        return (OperatorAliasMap{expr.exp} ?? expr.exp) == DP_OP_AND
            && !(any !($1 instanceof hash<DataProviderExpression>), expr.args);
    }

    #! Returns the conditions of an "and" in their order, with those of each "and" in it
    private static list<hash<DataProviderExpression>> getConditions(hash<DataProviderExpression> expr) {
        list<hash<DataProviderExpression>> conditions();
        foreach hash<DataProviderExpression> arg in (expr.args) {
            if (isConjunction(arg)) {
                conditions += getConditions(arg);
            } else {
                push conditions, arg;
            }
        }
        return conditions;
    }

    #! Builds the mask of the rows for which the expression is @ref True, if it is made of supported comparisons
    /** @param block the DataFrame or ColumnarResult block
        @param expr the expression
        @param columns the columns with missing values
        @param negated @ref True to build the mask of the rows for which the expression is @ref False; a row for which
        it is unknown is in neither mask

        @return the mask, or @ref nothing if the expression has a part that is evaluated for each row
    */
    private static *auto buildKnownMask(auto block, hash<DataProviderExpression> expr, ColumnarMissingValues columns,
            bool negated = False) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT) {
            *auto combined;
            foreach auto arg in (expr.args) {
                *auto mask = arg instanceof hash<DataProviderExpression>
                    ? buildKnownMask(block, arg, columns, op == DP_SEARCH_OP_NOT ? !negated : negated)
                    : NOTHING;
                if (!exists mask) {
                    return;
                }
                combined = exists combined ? combineKnownMasks(block, combined, mask, (op == DP_OP_AND) != negated)
                    : mask;
            }
            return combined;
        }

        ColumnarArgument leaf(expr);
        *string field = getNullCheckField(leaf, op);
        if (field) {
            return getValueMask(block, field, (op == DP_OP_IS_NOT_NULL) != negated);
        }
        if (!KnownMaskOps{op} || expr.args.size() < 2) {
            return;
        }
        # a calculation with a value that is missing has no value; only the evaluation by rows knows that
        if (any ($1 instanceof hash<DataProviderExpression> && hasMissingValue(columns, $1)), expr.args) {
            return;
        }
        *hash<auto> comparison = isComparisonOperator(op) ? getDataFrameComparison(leaf, op) : NOTHING;
        if (comparison) {
            field = comparison.field;
            if (dp_is_missing(comparison.value)) {
                # only "==" and "!=" ask if there is a value
                return comparison.op == DP_SEARCH_OP_EQ || comparison.op == DP_SEARCH_OP_NE
                    ? getValueMask(block, field, (comparison.op == DP_SEARCH_OP_NE) != negated)
                    : NOTHING;
            }
        } else {
            if (!isTopLevelFieldReference(expr.args[0])
                || (any !isScalarComparisonArg($1) || hasMissingConstant($1.arg), leaf.getArgs()[1..])) {
                return;
            }
            field = expr.args[0].field;
        }
        bool columnar = AbstractDataProcessor::isColumnarResult(block);
        *auto mask = columnar ? buildBufferMask(block, expr) : buildDataFrameMask(block, expr);
        if (!exists mask) {
            return;
        }
        if (negated) {
            mask = columnar ? block.invertMask(mask) : mask.invert();
        }
        return combineKnownMasks(block, mask, getValueMask(block, field, True), True);
    }

    #! Returns the mask of the rows that have a value in a column, or of the rows that have none
    private static auto getValueMask(auto block, string field, bool has_value) {
        return AbstractDataProcessor::isColumnarResult(block)
            ? block.nullMask(field, has_value)
            : block.column(field).compare(has_value ? "!=" : "==", NOTHING);
    }

    #! Combines two masks of a block
    private static auto combineKnownMasks(auto block, auto lhs, auto rhs, bool both) {
        if (AbstractDataProcessor::isColumnarResult(block)) {
            return block.combineMasks(lhs, rhs, both ? DP_OP_AND : DP_OP_OR);
        }
        return both ? lhs.intersect(rhs) : lhs.unionWith(rhs);
    }

    #! Filters a DataFrame block by one expression
    private static auto filterDataFrameExpression(auto df, hash<DataProviderExpression> expr) {
        *auto mask = buildDataFrameMask(df, expr);
        return exists mask ? df.filter(mask) : filterDataFrameWithoutMask(df, expr);
    }

    #! Filters a DataFrame block by an expression for which buildDataFrameMask() has no mask
    private static auto filterDataFrameWithoutMask(auto df, hash<DataProviderExpression> expr) {
        *auto columnar_filtered = filterDataFrameWithBufferMask(df, expr);
        if (exists columnar_filtered) {
            return columnar_filtered;
        }

        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_OP_AND || expr.exp == "AND") {
            auto filtered = df;
            foreach auto arg in (expr.args) {
                if (!(arg instanceof hash<DataProviderExpression>)) {
                    return filterDataFrameViaRows(df, expr);
                }
                filtered = filterDataFrameExpression(filtered, arg);
            }
            return filtered;
        }

        *hash<auto> comparison = getDataFrameComparison(new ColumnarArgument(expr), op);
        if (!comparison) {
            return filterDataFrameViaRows(df, expr);
        }
        return applyDataFrameComparison(df, expr, comparison.field, comparison.op, comparison.value);
    }

    #! Filters a DataFrame through ColumnarResult when the expression has a dense mask implementation
    private static *auto filterDataFrameWithBufferMask(auto df, hash<DataProviderExpression> expr) {
        auto records = df.toColumnarResult();
        *auto mask = buildBufferMask(records, expr);
        if (!exists mask) {
            return;
        }

        return AbstractDataProcessor::getDataFrameClass().newObject(records.filter(mask).toColumnHash());
    }

    #! Builds a vectorized DataFrame row mask, if the expression is supported
    private static *auto buildDataFrameMask(auto df, hash<DataProviderExpression> expr) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_OP_AND || op == DP_OP_OR) {
            *auto combined;
            foreach auto arg in (expr.args) {
                if (!(arg instanceof hash<DataProviderExpression>)) {
                    return;
                }
                *auto mask = buildDataFrameMask(df, arg);
                if (!exists mask) {
                    return;
                }
                combined = !exists combined
                    ? mask
                    : (op == DP_OP_AND ? combined.intersect(mask) : combined.unionWith(mask));
            }
            return combined;
        }

        if (op == DP_SEARCH_OP_NOT) {
            if (expr.args.size() != 1 || !(expr.args[0] instanceof hash<DataProviderExpression>)) {
                return;
            }
            *auto mask = buildDataFrameMask(df, expr.args[0]);
            if (exists mask) {
                return mask.invert();
            }
            return;
        }

        # each check is only for operators of its own; what it does not support is a comparison or has no mask
        ColumnarArgument leaf(expr);
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_OP_ABSOLUTE_EQ:
            case DP_OP_ABSOLUTE_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                break;

            case DP_OP_IS_NULL:
            case DP_OP_IS_NOT_NULL: {
                *string null_field = getNullCheckField(leaf, op);
                if (null_field) {
                    return df.column(null_field).compare(op == DP_OP_IS_NULL ? "==" : "!=", NOTHING);
                }
                break;
            }

            case DP_OP_RANGE: {
                *hash<auto> range = getRangeComparison(leaf, op);
                if (range) {
                    return buildDataFrameRangeMask(df, range{"expr"}, range{"low"}, range{"high"});
                }
                break;
            }

            case DP_SEARCH_OP_BETWEEN: {
                *hash<auto> between = getBetweenComparison(leaf, op);
                if (between) {
                    return buildDataFrameBetweenMask(df, between{"expr"}, between{"low"}, between{"high"});
                }
                break;
            }

            case DP_SEARCH_OP_IN:
            case DP_OP_NOT_IN: {
                *hash<auto> in_comparison = getInComparison(leaf, op);
                if (in_comparison) {
                    return buildDataFrameInMask(df, in_comparison{"expr"}, in_comparison{"values"},
                        in_comparison{"negated"});
                }
                break;
            }

            case DP_OP_CONTAINS:
            case DP_OP_CONTAINS_ANY:
            case DP_OP_STARTS_WITH:
            case DP_OP_ENDS_WITH: {
                *hash<auto> string_predicate = getStringPredicate(leaf, op);
                if (string_predicate) {
                    return buildDataFrameStringMask(df, string_predicate.expr, string_predicate.op,
                        string_predicate.value, string_predicate.ignore_case, string_predicate.locale_options);
                }
                break;
            }

            case DP_OP_LIKE:
            case DP_OP_REGEX_MATCH:
            case DP_OP_REGEX_NMATCH: {
                *hash<auto> pattern_predicate = getPatternPredicate(leaf, op);
                if (pattern_predicate) {
                    return buildDataFramePatternMask(df, pattern_predicate.expr, pattern_predicate.pattern,
                        pattern_predicate.options, pattern_predicate.negated);
                }
                break;
            }

            default: {
                *auto truthy_mask = buildDataFrameTruthyMask(df, leaf, op);
                if (exists truthy_mask) {
                    return truthy_mask;
                }
                break;
            }
        }

        *hash<auto> comparison = getDataFrameComparison(leaf, op);
        if (comparison) {
            return buildDataFrameComparisonMask(df, comparison.field, comparison.op, comparison.value);
        }

        *hash<auto> computed_comparison = getComputedComparison(leaf, op);
        if (computed_comparison) {
            return buildDataFrameComputedComparisonMask(df, computed_comparison{"expr"}, computed_comparison{"op"},
                computed_comparison{"value"});
        }

        *hash<auto> vector_comparison = getVectorComparison(leaf, op);
        if (vector_comparison) {
            return buildDataFrameVectorComparisonMask(df, vector_comparison{"lhs"}, vector_comparison{"op"},
                vector_comparison{"rhs"});
        }
        return;
    }

    #! Builds a DataFrame row mask for one scalar comparison, if supported
    private static *auto buildDataFrameComparisonMask(auto df, string field, string op, auto value) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                # a number is compared with each value as DPQL compares a float with a number, by row
                if (value.typeCode() == NT_NUMBER) {
                    return;
                }
                if (value.typeCode() == NT_STRING) {
                    value = getDataFrameTextValue(df, field, value);
                }
                if (isComparedByValue(df, field, value)) {
                    return makeDataFrameRowMaskFromMask(compareVectorToMask(df.getColumn(field), op, value, True));
                }
                return df.column(field).compare(op, value);
        }
        return;
    }

    #! Returns the number that short text stands for if it is compared with a column of numbers; otherwise the text
    /** The text is converted once, and the column is compared in native code
    */
    private static auto getDataFrameTextValue(auto df, string field, string value) {
        *hash<auto> numbers = dp_text_numbers(value);
        if (!numbers) {
            return value;
        }
        *string type = getDataFrameColumnType(df, field);
        if (type != "float64" && type != "int64") {
            return value;
        }
        auto n = getColumnNumber(numbers, type == "float64");
        return n.typeCode() == NT_NUMBER ? value : n;
    }

    #! Returns the number to compare with a column of floats or integers
    /** Short text has too few digits to be a whole number as a float if it has a fraction, so a column of integers can
        be compared with the float

        @param numbers the result of dp_text_numbers()
        @param floating @ref True for a column of floats
    */
    private static auto getColumnNumber(hash<auto> numbers, bool floating) {
        return floating || (numbers.exact.typeCode() == NT_NUMBER && numbers.floating.typeCode() == NT_FLOAT)
            ? numbers.floating
            : numbers.exact;
    }

    #! Returns the name of the type of a column of a DataFrame, or @ref nothing if there is no such column
    private static *string getDataFrameColumnType(auto df, string field) {
        list<string> types = df.dtypes();
        return (map {$1: types[$#]}, df.columnNames()){field};
    }

    #! Returns @ref True if a DataFrame would compare a column with a value differently from a single record
    /** A DataFrame compares text with a number as the operators of the language do.  A single record takes longer text
        and text with an exponent as a number, and short text as the number that it stands for; such text can be the
        value, or be in the column.  A column of numbers is compared with short text in native code (see
        getDataFrameTextValue()).
    */
    private static bool isComparedByValue(auto df, string field, auto value) {
        bool text = value.typeCode() == NT_STRING;
        if (text ? !DataProvider::isNumberText(value)
            : (value.typeCode() != NT_INT && value.typeCode() != NT_FLOAT)) {
            return False;
        }
        *string type = getDataFrameColumnType(df, field);
        if (!text) {
            return type == "string";
        }
        return type == "auto" || (dp_cmp_text(value, 0).typeCode() != NT_STRING
            && (type == "float64" || type == "int64"));
    }

    #! Builds a DataFrame row mask for one between expression, if supported
    private static *auto buildDataFrameBetweenMask(auto df, auto value_expr, auto low, auto high) {
        auto lower = buildDataFrameComputedComparisonMask(df, value_expr, DP_SEARCH_OP_GE, low);
        auto upper = buildDataFrameComputedComparisonMask(df, value_expr, DP_SEARCH_OP_LE, high);
        return lower.intersect(upper);
    }

    #! Builds a DataFrame row mask for an inRange expression, if supported
    private static *auto buildDataFrameRangeMask(auto df, auto value_expr, auto low, auto high) {
        auto lower = buildDataFrameComputedComparisonMask(df, value_expr, DP_SEARCH_OP_GE, low);
        auto upper = buildDataFrameComputedComparisonMask(df, value_expr, DP_SEARCH_OP_LT, high);
        return lower.intersect(upper);
    }

    #! Builds a DataFrame row mask for one in/not-in expression, if supported
    private static *auto buildDataFrameInMask(auto df, auto value_expr, list<auto> values, bool negated) {
        *auto combined;
        foreach auto value in (values) {
            auto mask = buildDataFrameComputedComparisonMask(df, value_expr, DP_SEARCH_OP_EQ, value);
            combined = !exists combined ? mask : combined.unionWith(mask);
        }
        return exists combined ? (negated ? combined.invert() : combined) : NOTHING;
    }

    #! Builds a DataFrame truthiness mask from a field or supported computed expression
    private static *auto buildDataFrameTruthyMask(auto df, ColumnarArgument expr, string op) {
        ColumnarArgument value_arg = expr;
        if (op == DP_EXPR_VALUE || op == DP_OP_HAS_VALUE) {
            if (expr.getArgs().size() != 1) {
                return;
            }
            value_arg = expr.getArgs()[0];
        }

        if (!isVectorizableValueArg(value_arg)) {
            return;
        }
        auto value_expr = value_arg.arg;

        hash<auto> column_cache;
        list<bool> mask = ();
        int rows = df.shape().rows;
        for (int i = 0; i < rows; ++i) {
            push mask, valueMatchesTruthyOp(evalDataFrameExpressionValue(df, value_expr, i, \column_cache), op);
        }
        return makeDataFrameRowMask(mask);
    }

    #! Builds a DataFrame row mask for one computed expression comparison
    private static *auto buildDataFrameComputedComparisonMask(auto df, auto value_expr, string op, auto value) {
        *auto mask = buildDataFrameBufferComputedComparisonMask(df, value_expr, op, value);
        if (exists mask) {
            return mask;
        }

        hash<auto> column_cache;
        return buildDataFrameExpressionComparisonMask(df, value_expr, op, value, \column_cache);
    }

    #! Builds a DataFrame row mask for one expression-to-expression comparison
    private static auto buildDataFrameVectorComparisonMask(auto df, auto lhs_expr, string op, auto rhs_expr) {
        *auto dense_mask = buildDataFrameBufferVectorComparisonMask(df, lhs_expr, op, rhs_expr);
        if (exists dense_mask) {
            return dense_mask;
        }

        hash<auto> column_cache;
        list<bool> mask = ();
        int rows = df.shape().rows;
        for (int i = 0; i < rows; ++i) {
            push mask, compareScalar(
                evalDataFrameExpressionValue(df, lhs_expr, i, \column_cache),
                op,
                evalDataFrameExpressionValue(df, rhs_expr, i, \column_cache));
        }
        return makeDataFrameRowMask(mask);
    }

    #! Builds a DataFrame row mask through ColumnarResult dense expression evaluation
    private static *auto buildDataFrameBufferComputedComparisonMask(auto df, auto value_expr, string op, auto value) {
        auto records = df.toColumnarResult();
        *auto mask = buildBufferComputedComparisonMask(records, value_expr, op, value);
        if (exists mask) {
            return makeDataFrameRowMaskFromMask(mask);
        }
        return;
    }

    #! Builds a DataFrame expression-to-expression row mask through ColumnarResult dense expression evaluation
    private static *auto buildDataFrameBufferVectorComparisonMask(auto df, auto lhs_expr, string op, auto rhs_expr) {
        auto records = df.toColumnarResult();
        *auto mask = buildBufferVectorComparisonMask(records, lhs_expr, op, rhs_expr);
        if (exists mask) {
            return makeDataFrameRowMaskFromMask(mask);
        }
        return;
    }

    #! Builds a DataFrame row mask from one expression compared with a scalar
    private static auto buildDataFrameExpressionComparisonMask(auto df, auto value_expr, string op, auto value,
            reference<hash<auto>> column_cache) {
        list<bool> mask = ();
        int rows = df.shape().rows;
        for (int i = 0; i < rows; ++i) {
            push mask, compareScalar(evalDataFrameExpressionValue(df, value_expr, i, \column_cache), op, value);
        }
        return makeDataFrameRowMask(mask);
    }

    #! Evaluates a supported expression against one DataFrame row without materializing row hashes
    private static auto evalDataFrameExpressionValue(auto df, auto arg, int row,
            reference<hash<auto>> column_cache) {
        if (isTopLevelFieldReference(arg)) {
            return getDataFrameColumnValues(df, arg.field, \column_cache)[row];
        }

        if (arg instanceof hash<DataProviderExpression>) {
            string op = OperatorAliasMap{arg.exp} ?? arg.exp;
            if (op == DP_EXPR_VALUE) {
                return evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
            }
            if (isArithmeticOperator(op)) {
                auto result = evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
                for (int i = 1; i < arg.args.size(); ++i) {
                    result = applyArithmetic(op, result,
                        evalDataFrameExpressionValue(df, arg.args[i], row, \column_cache));
                }
                return result;
            }
            if (isNumericFunction(op)) {
                return applyNumericFunction(op, evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                    arg.args.size() > 1 ? evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache) : 0);
            }
            if (isTrimFunction(op)) {
                return applyTrimFunction(op, evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                    arg.args.size() > 1 ? evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache) : NOTHING);
            }
            if (isDatePartFunction(op)) {
                return applyDatePartFunction(op, evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache));
            }
            if (isComparisonOperator(op) && arg.args.size() == 2) {
                return compareScalar(evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache), op,
                    evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache));
            }
            switch (op) {
                case DP_OP_AND:
                    return all valueTruthy(evalDataFrameExpressionValue(df, $1, row, \column_cache)), arg.args;
                case DP_OP_OR:
                    return any valueTruthy(evalDataFrameExpressionValue(df, $1, row, \column_cache)), arg.args;
                case DP_SEARCH_OP_NOT:
                    return !valueTruthy(evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache));
                case DP_SEARCH_OP_BETWEEN: {
                    auto value = evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
                    return compareScalar(value, DP_SEARCH_OP_GE,
                            evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache))
                        && compareScalar(value, DP_SEARCH_OP_LE,
                            evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache));
                }
                case DP_OP_RANGE: {
                    auto value = evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
                    return compareScalar(value, DP_SEARCH_OP_GE,
                            evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache))
                        && compareScalar(value, DP_SEARCH_OP_LT,
                            evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache));
                }
                case DP_SEARCH_OP_IN:
                case DP_OP_NOT_IN:
                    return evalInPredicate(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValues(df, arg.args[1..], row, \column_cache),
                        op == DP_OP_NOT_IN);
                case DP_OP_CONTAINS:
                case DP_OP_STARTS_WITH:
                case DP_OP_ENDS_WITH:
                    return evalStringPredicateValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache), op,
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache)
                            : False);
                case DP_OP_CONTAINS_ANY: {
                    hash<auto> parsed_args = splitContainsAnyArguments(
                        evalDataFrameExpressionValues(df, arg.args[1..], row, \column_cache));
                    return evalStringPredicateValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache), op,
                        parsed_args.values, parsed_args.options);
                }
                case DP_OP_LIST_CONTAINS:
                    return evalListContainsValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache));
                case DP_OP_LIST_CONTAINS_ANY:
                    return evalListContainsAnyValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValues(df, arg.args[1..], row, \column_cache));
                case DP_OP_LIKE:
                    return evalLikePredicateValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache)
                            : False,
                        False);
                case DP_OP_REGEX_MATCH:
                case DP_OP_REGEX_NMATCH:
                    return evalRegexPredicateValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache)
                            : (),
                        op == DP_OP_REGEX_NMATCH);
                case DP_OP_TO_LOWER: {
                    softstring value = evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
                    return value.lwr();
                }
                case DP_OP_TO_UPPER: {
                    softstring value = evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache);
                    return value.upr();
                }
                case DP_FUNC_COALESCE:
                    foreach auto sub_arg in (arg.args) {
                        auto value = evalDataFrameExpressionValue(df, sub_arg, row, \column_cache);
                        if (exists value && value !== NULL) {
                            return value;
                        }
                    }
                    return NOTHING;
                case DP_FUNC_NULLIF:
                    return dp_nullif(evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache));
                case DP_FUNC_CONCAT:
                    return concatValues(evalDataFrameExpressionValues(df, arg.args, row, \column_cache));
                case DP_OP_TERNARY:
                    return valueTruthy(evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache))
                        ? evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache)
                        : evalDataFrameExpressionValue(df, arg.args[2], row, \column_cache);
                case DP_FUNC_INDEX:
                    return applyIndexAccessorValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValue(df, arg.args[1], row, \column_cache));
                case DP_FUNC_SLICE:
                    return applySliceAccessorValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValues(df, arg.args[1..], row, \column_cache));
                case DP_FUNC_KEY:
                    return applyKeyAccessorValue(
                        evalDataFrameExpressionValue(df, arg.args[0], row, \column_cache),
                        evalDataFrameExpressionValues(df, arg.args[1..], row, \column_cache));
            }
        }

        return unwrapComparisonValue(arg);
    }

    #! Evaluates a list of DataFrame expression arguments for one row
    private static list<auto> evalDataFrameExpressionValues(auto df, list<auto> args, int row,
            reference<hash<auto>> column_cache) {
        list<auto> values = ();
        foreach auto arg in (args) {
            push values, evalDataFrameExpressionValue(df, arg, row, \column_cache);
        }
        return values;
    }

    #! Returns cached DataFrame column values for expression evaluation
    private static list<auto> getDataFrameColumnValues(auto df, string field, reference<hash<auto>> column_cache) {
        if (!column_cache.hasKey(field)) {
            column_cache{field} = df.column(field).values();
        }
        return column_cache{field};
    }

    #! Builds a boolean buffer/list mask for a ColumnarResult, if supported
    private static *auto buildBufferMask(auto records, hash<DataProviderExpression> expr) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_OP_AND || op == DP_OP_OR) {
            *auto combined;
            foreach auto arg in (expr.args) {
                if (!(arg instanceof hash<DataProviderExpression>)) {
                    return;
                }
                *auto mask = buildBufferMask(records, arg);
                if (!exists mask) {
                    return;
                }
                combined = !exists combined ? mask : records.combineMasks(combined, mask, op);
            }
            return combined;
        }

        if (op == DP_SEARCH_OP_NOT) {
            if (expr.args.size() != 1 || !(expr.args[0] instanceof hash<DataProviderExpression>)) {
                return;
            }
            *auto mask = buildBufferMask(records, expr.args[0]);
            if (exists mask) {
                return records.invertMask(mask);
            }
            return;
        }

        # each check is only for operators of its own; what it does not support is a comparison or has no mask
        ColumnarArgument leaf(expr);
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_OP_ABSOLUTE_EQ:
            case DP_OP_ABSOLUTE_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                break;

            case DP_OP_IS_NULL:
            case DP_OP_IS_NOT_NULL: {
                *string null_field = getNullCheckField(leaf, op);
                if (null_field) {
                    return records.nullMask(null_field, op == DP_OP_IS_NOT_NULL);
                }
                break;
            }

            case DP_OP_RANGE: {
                *hash<auto> range = getRangeComparison(leaf, op);
                if (range) {
                    return buildBufferRangeMask(records, range{"expr"}, range{"low"}, range{"high"});
                }
                break;
            }

            case DP_SEARCH_OP_BETWEEN: {
                *hash<auto> between = getBetweenComparison(leaf, op);
                if (between) {
                    return buildBufferBetweenMask(records, between{"expr"}, between{"low"}, between{"high"});
                }
                break;
            }

            case DP_SEARCH_OP_IN:
            case DP_OP_NOT_IN: {
                *hash<auto> in_comparison = getInComparison(leaf, op);
                if (in_comparison) {
                    return buildBufferInMask(records, in_comparison{"expr"}, in_comparison{"values"},
                        in_comparison{"negated"});
                }
                break;
            }

            case DP_OP_CONTAINS:
            case DP_OP_CONTAINS_ANY:
            case DP_OP_STARTS_WITH:
            case DP_OP_ENDS_WITH: {
                *hash<auto> string_predicate = getStringPredicate(leaf, op);
                if (string_predicate) {
                    return buildBufferStringMask(records, string_predicate.expr, string_predicate.op,
                        string_predicate.value, string_predicate.ignore_case, string_predicate.locale_options);
                }
                break;
            }

            case DP_OP_LIKE:
            case DP_OP_REGEX_MATCH:
            case DP_OP_REGEX_NMATCH: {
                *hash<auto> pattern_predicate = getPatternPredicate(leaf, op);
                if (pattern_predicate) {
                    return buildBufferPatternMask(records, pattern_predicate.expr, pattern_predicate.pattern,
                        pattern_predicate.options, pattern_predicate.negated);
                }
                break;
            }

            default: {
                *auto truthy_mask = buildBufferTruthyMask(records, leaf, op);
                if (exists truthy_mask) {
                    return truthy_mask;
                }
                break;
            }
        }

        *hash<auto> comparison = getDataFrameComparison(leaf, op);
        if (!comparison || !exists comparison.value || comparison.value.typeCode() == NT_NULL) {
            *hash<auto> computed_comparison = getComputedComparison(leaf, op);
            if (computed_comparison) {
                return buildBufferComputedComparisonMask(records, computed_comparison{"expr"},
                    computed_comparison{"op"}, computed_comparison{"value"});
            }
            *hash<auto> vector_comparison = getVectorComparison(leaf, op);
            if (vector_comparison) {
                return buildBufferVectorComparisonMask(records, vector_comparison{"lhs"},
                    vector_comparison{"op"}, vector_comparison{"rhs"});
            }
            return;
        }
        return buildBufferComparisonMask(records, comparison.field, comparison.op, comparison.value);
    }

    #! Builds a boolean buffer mask for one dense column comparison
    private static *auto buildBufferComparisonMask(auto records, string field, string op, auto value) {
        auto column = records.getColumn(field);
        if (column.typeCode() != NT_BUFFER) {
            return;
        }
        value = normalizeColumnarComparisonValue(records, field, value);
        bool by_value = isTextWithNumber(records, <DataProviderFieldReference>{"field": field}, column, value);
        if (value.typeCode() == NT_NUMBER || (value.typeCode() == NT_FLOAT && isDecimalOperand(column))
                || column.fullType() == "buffer<*decimal128>" || by_value) {
            # a float element is compared with a number as DPQL compares them, element by element; so is text
            return compareVectorToMask(column, op, value, by_value);
        }

        switch (op) {
            case DP_SEARCH_OP_EQ:
                return column == value;
            case DP_SEARCH_OP_NE:
                return column != value;
            case DP_SEARCH_OP_GT:
                return column > value;
            case DP_SEARCH_OP_GE:
                return column >= value;
            case DP_SEARCH_OP_LT:
                return column < value;
            case DP_SEARCH_OP_LE:
                return column <= value;
        }
        return compareVectorToMask(column, op, value, False);
    }

    #! Builds a boolean buffer mask for one dense between expression
    private static *auto buildBufferBetweenMask(auto records, auto value_expr, auto low, auto high) {
        *auto lower = buildBufferComputedComparisonMask(records, value_expr, DP_SEARCH_OP_GE, low);
        if (!exists lower) {
            return;
        }
        *auto upper = buildBufferComputedComparisonMask(records, value_expr, DP_SEARCH_OP_LE, high);
        if (!exists upper) {
            return;
        }
        return records.combineMasks(lower, upper, DP_OP_AND);
    }

    #! Builds a boolean buffer mask for an inRange expression, if supported
    private static *auto buildBufferRangeMask(auto records, auto value_expr, auto low, auto high) {
        *auto lower = buildBufferComputedComparisonMask(records, value_expr, DP_SEARCH_OP_GE, low);
        if (!exists lower) {
            return;
        }
        *auto upper = buildBufferComputedComparisonMask(records, value_expr, DP_SEARCH_OP_LT, high);
        if (!exists upper) {
            return;
        }
        return records.combineMasks(lower, upper, DP_OP_AND);
    }

    #! Builds a boolean buffer mask for one dense in/not-in expression
    private static *auto buildBufferInMask(auto records, auto value_expr, list<auto> values, bool negated) {
        *auto combined;
        foreach auto value in (values) {
            *auto mask = buildBufferComputedComparisonMask(records, value_expr, DP_SEARCH_OP_EQ, value);
            if (!exists mask) {
                return;
            }
            combined = !exists combined ? mask : records.combineMasks(combined, mask, DP_OP_OR);
        }
        if (!exists combined) {
            return;
        }
        return negated ? records.invertMask(combined) : combined;
    }

    #! Converts Qore date comparison values to dense temporal microseconds for ColumnarResult fields
    private static auto normalizeColumnarComparisonValue(auto records, string field, auto value) {
        if (!AbstractDataProcessor::isColumnarResult(records)) {
            return value;
        }
        *hash<auto> schema = getColumnarResultFieldSchema(records, field);
        if (!isDenseTemporalSchema(schema) || !exists value || value.typeCode() == NT_NULL
                || value.typeCode() != NT_DATE) {
            return value;
        }
        return schema.kind == "duration" ? get_duration_microseconds(value) : get_epoch_microseconds(value);
    }

    #! Returns recursive schema metadata for a ColumnarResult field, if available
    private static *hash<auto> getColumnarResultFieldSchema(auto records, string field) {
        foreach hash<auto> schema in (records.schemaV2()) {
            if (schema.name == field) {
                return schema;
            }
        }
        return;
    }

    #! Returns True if schema represents dense int64 temporal storage
    private static bool isDenseTemporalSchema(*hash<auto> schema) {
        if (!schema) {
            return False;
        }
        return (schema.kind == "date" || schema.kind == "timestamp" || schema.kind == "duration")
            && (!schema.hasKey("buffer_type") || schema.buffer_type == "int64");
    }

    #! Builds a boolean buffer mask from a field or supported computed expression
    private static *auto buildBufferTruthyMask(auto records, ColumnarArgument expr, string op) {
        ColumnarArgument value_arg = expr;
        if (op == DP_EXPR_VALUE || op == DP_OP_HAS_VALUE) {
            if (expr.getArgs().size() != 1) {
                return;
            }
            value_arg = expr.getArgs()[0];
        }

        if (!isVectorizableValueArg(value_arg)) {
            return;
        }
        auto value_expr = value_arg.arg;

        *hash<auto> value = evalBufferExpressionValue(records, value_expr);
        if (!value || !value.vector) {
            return;
        }
        return buildTruthyMaskFromVector(value.value, op);
    }

    #! Builds a boolean buffer mask for one computed expression comparison
    private static *auto buildBufferComputedComparisonMask(auto records, auto value_expr, string op, auto value) {
        *hash<auto> vector = evalBufferExpressionValue(records, value_expr);
        if (!vector || !vector.vector) {
            return;
        }
        *string field = getTopLevelFieldReferenceName(value_expr);
        if (field) {
            value = normalizeColumnarComparisonValue(records, field, value);
        }
        return compareVectorToMask(vector.value, op, value, isTextWithNumber(records, value_expr, vector.value, value));
    }

    #! Builds a boolean buffer mask for one expression-to-expression comparison
    private static *auto buildBufferVectorComparisonMask(auto records, auto lhs_expr, string op, auto rhs_expr) {
        *hash<auto> lhs = evalBufferExpressionValue(records, lhs_expr);
        *hash<auto> rhs = evalBufferExpressionValue(records, rhs_expr);
        if (!lhs || !rhs || !lhs.vector || !rhs.vector) {
            return;
        }
        return compareVectorsToMask(lhs.value, op, rhs.value, isTextWithNumber(records, lhs_expr, lhs.value, rhs.value,
            rhs_expr));
    }

    #! Evaluates a supported expression against a ColumnarResult, preserving dense buffers when possible
    private static *hash<auto> evalBufferExpressionValue(auto records, auto arg) {
        if (isTopLevelFieldReference(arg)) {
            return {"value": records.getColumn(arg.field), "vector": True};
        }

        if (arg instanceof hash<DataProviderExpression>) {
            string op = OperatorAliasMap{arg.exp} ?? arg.exp;
            if (op == DP_EXPR_VALUE) {
                return evalBufferExpressionValue(records, arg.args[0]);
            }
            if (isArithmeticOperator(op)) {
                return evalBufferArithmeticExpression(records, arg, op);
            }
            switch (op) {
                case DP_OP_TO_LOWER:
                case DP_OP_TO_UPPER:
                case DP_FUNC_ABS:
                case DP_FUNC_ROUND:
                case DP_FUNC_FLOOR:
                case DP_FUNC_CEIL:
                case DP_FUNC_TRIM:
                case DP_FUNC_LTRIM:
                case DP_FUNC_RTRIM:
                case DP_FUNC_CONCAT:
                case DP_FUNC_NULLIF:
                case DP_FUNC_COALESCE:
                case DP_OP_TERNARY:
                case DP_FUNC_GET_YEAR:
                case DP_FUNC_GET_MONTH:
                case DP_FUNC_GET_DAY:
                case DP_FUNC_GET_HOUR:
                case DP_FUNC_GET_MINUTE:
                case DP_FUNC_GET_SECOND:
                case DP_FUNC_INDEX:
                case DP_FUNC_SLICE:
                case DP_FUNC_KEY:
                case DP_OP_LIST_CONTAINS:
                case DP_OP_LIST_CONTAINS_ANY:
                case DP_OP_CONTAINS:
                case DP_OP_CONTAINS_ANY:
                case DP_OP_STARTS_WITH:
                case DP_OP_ENDS_WITH:
                case DP_OP_LIKE:
                case DP_OP_REGEX_MATCH:
                case DP_OP_REGEX_NMATCH:
                    return evalBufferExpressionAsList(records, arg);
            }
            if (isComparisonOperator(op) || op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT
                    || op == DP_SEARCH_OP_BETWEEN || op == DP_OP_RANGE || op == DP_SEARCH_OP_IN
                    || op == DP_OP_NOT_IN) {
                return evalBufferExpressionAsList(records, arg);
            }
        }

        return {"value": unwrapComparisonValue(arg), "vector": False};
    }

    private static bool isDecimalOperand(auto value) {
        return value.typeCode() == NT_NUMBER || (value.typeCode() == NT_BUFFER
            && inlist(value.fullType(), ("buffer<decimal128>", "buffer<*decimal128>")));
    }

    #! Returns @ref True if one side of a comparison is text and the other one a number
    /** The operators of a buffer refuse such a pair; each value is compared as in a single record.  The integers of a
        column of dates or durations are no numbers of the record, so the pair is still refused for them, also in a
        calculation.
    */
    private static bool isTextWithNumber(auto records, auto lhs_expr, auto lhs, auto rhs, auto rhs_expr = NOTHING) {
        *bool lhs_text = isText(lhs);
        *bool rhs_text = isText(rhs);
        if (!exists lhs_text || !exists rhs_text || lhs_text == rhs_text) {
            return False;
        }
        return !AbstractDataProcessor::isColumnarResult(records)
            || (!hasTemporalColumn(records, lhs_expr) && !hasTemporalColumn(records, rhs_expr));
    }

    #! Returns @ref True if a column of the expression has dates or durations as integers
    private static bool hasTemporalColumn(auto records, auto expr) {
        if (isTopLevelFieldReference(expr)) {
            return isDenseTemporalSchema(getColumnarResultFieldSchema(records, expr.field));
        }
        return expr instanceof hash<DataProviderExpression> && (any hasTemporalColumn(records, $1), expr.args);
    }

    #! Returns @ref True for text, @ref False for a number, and @ref nothing for another value; a buffer by its type
    private static *bool isText(auto value) {
        switch (value.typeCode()) {
            case NT_STRING:
                return True;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return False;
            case NT_BUFFER: {
                string type = value.fullType();
                return type.find("string") >= 0 ? True : (type.find("bool") >= 0 ? NOTHING : False);
            }
        }
        return;
    }

    private static bool isFloatBuffer(auto value) {
        return inlist(value.fullType(), ("buffer<float64>", "buffer<*float64>",
            "buffer<float32>", "buffer<*float32>"));
    }

    #! Returns True if the remainder with this operand can be calculated for a whole column
    private static bool isFloatOperand(auto value) {
        return value.typeCode() == NT_FLOAT || isFloatBuffer(value);
    }

    #! Evaluates a supported arithmetic expression against a ColumnarResult
    private static *hash<auto> evalBufferArithmeticExpression(auto records, hash<DataProviderExpression> expr,
            string op) {
        *hash<auto> result = evalBufferExpressionValue(records, expr.args[0]);
        if (!result) {
            return;
        }

        for (int i = 1; i < expr.args.size(); ++i) {
            *hash<auto> rhs = evalBufferExpressionValue(records, expr.args[i]);
            if (!rhs) {
                return;
            }
            if (result.vector || rhs.vector) {
                # text operands in -, *, /, % follow row text-number conversion and error rules
                if (op != DP_OP_PLUS && (isText(result.value) || isText(rhs.value))) {
                    return evalBufferExpressionAsList(records, expr);
                }
                # A dense kernel can convert a number scalar to the buffer element type or a
                # decimal buffer to doubles. Both lose the decimal semantics of the row expression.
                if (isDecimalOperand(result.value) || isDecimalOperand(rhs.value)) {
                    auto left = result.value;
                    auto right = rhs.value;
                    auto dense = try_decimal_buffer_op(
                        left.typeCode() == NT_FLOAT ? DataProvider::floatToNumber(left) : left,
                        right.typeCode() == NT_FLOAT ? DataProvider::floatToNumber(right) : right, op);
                    if (exists dense) {
                        result = {"value": dense, "vector": True};
                        continue;
                    }
                    return evalBufferExpressionAsList(records, expr);
                }
                # there is no remainder of whole columns without a float
                if (op == DP_OP_MOD && !isFloatOperand(result.value) && !isFloatOperand(rhs.value)) {
                    return evalBufferExpressionAsList(records, expr);
                }
                if (result.value.typeCode() == NT_BUFFER
                        && (!rhs.vector || rhs.value.typeCode() == NT_BUFFER)) {
                    result = {"value": applyArithmetic(op, result.value, rhs.value), "vector": True};
                    continue;
                }
                if (!result.vector && rhs.value.typeCode() == NT_BUFFER) {
                    result = {"value": applyArithmetic(op, result.value, rhs.value), "vector": True};
                    continue;
                }
                return evalBufferExpressionAsList(records, expr);
            }
            result = {"value": applyArithmetic(op, result.value, rhs.value), "vector": False};
        }
        return result;
    }

    #! Evaluates a supported expression as a list, preserving columnar execution without row hashes
    private static hash<auto> evalBufferExpressionAsList(auto records, auto arg) {
        hash<auto> column_cache;
        list<auto> values = ();
        int rows = records.numRows();
        for (int i = 0; i < rows; ++i) {
            push values, evalBufferExpressionValueAt(records, arg, i, \column_cache);
        }
        return {"value": values, "vector": True};
    }

    #! Evaluates a supported expression against one ColumnarResult row without materializing row hashes
    private static auto evalBufferExpressionValueAt(auto records, auto arg, int row,
            reference<hash<auto>> column_cache) {
        if (isTopLevelFieldReference(arg)) {
            return getBufferColumnValueAt(records, arg.field, row, \column_cache);
        }

        if (arg instanceof hash<DataProviderExpression>) {
            string op = OperatorAliasMap{arg.exp} ?? arg.exp;
            if (op == DP_EXPR_VALUE) {
                return evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
            }
            if (isArithmeticOperator(op)) {
                auto result = evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
                for (int i = 1; i < arg.args.size(); ++i) {
                    result = applyArithmetic(op, result,
                        evalBufferExpressionValueAt(records, arg.args[i], row, \column_cache));
                }
                return result;
            }
            if (isNumericFunction(op)) {
                return applyNumericFunction(op, evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                    arg.args.size() > 1 ? evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache) : 0);
            }
            if (isTrimFunction(op)) {
                return applyTrimFunction(op, evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                    arg.args.size() > 1 ? evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache)
                        : NOTHING);
            }
            if (isDatePartFunction(op)) {
                return applyDatePartFunction(op, evalBufferExpressionValueAt(records, arg.args[0], row,
                    \column_cache));
            }
            if (isComparisonOperator(op) && arg.args.size() == 2) {
                return compareScalar(evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache), op,
                    evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache));
            }
            switch (op) {
                case DP_OP_AND:
                    return all valueTruthy(evalBufferExpressionValueAt(records, $1, row, \column_cache)), arg.args;
                case DP_OP_OR:
                    return any valueTruthy(evalBufferExpressionValueAt(records, $1, row, \column_cache)), arg.args;
                case DP_SEARCH_OP_NOT:
                    return !valueTruthy(evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache));
                case DP_SEARCH_OP_BETWEEN: {
                    auto value = evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
                    return compareScalar(value, DP_SEARCH_OP_GE,
                            evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache))
                        && compareScalar(value, DP_SEARCH_OP_LE,
                            evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache));
                }
                case DP_OP_RANGE: {
                    auto value = evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
                    return compareScalar(value, DP_SEARCH_OP_GE,
                            evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache))
                        && compareScalar(value, DP_SEARCH_OP_LT,
                            evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache));
                }
                case DP_SEARCH_OP_IN:
                case DP_OP_NOT_IN:
                    return evalInPredicate(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValues(records, arg.args[1..], row, \column_cache),
                        op == DP_OP_NOT_IN);
                case DP_OP_CONTAINS:
                case DP_OP_STARTS_WITH:
                case DP_OP_ENDS_WITH:
                    return evalStringPredicateValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache), op,
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache)
                            : False);
                case DP_OP_CONTAINS_ANY: {
                    hash<auto> parsed_args = splitContainsAnyArguments(
                        evalBufferExpressionValues(records, arg.args[1..], row, \column_cache));
                    return evalStringPredicateValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache), op,
                        parsed_args.values, parsed_args.options);
                }
                case DP_OP_LIST_CONTAINS:
                    return evalListContainsValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache));
                case DP_OP_LIST_CONTAINS_ANY:
                    return evalListContainsAnyValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValues(records, arg.args[1..], row, \column_cache));
                case DP_OP_LIKE:
                    return evalLikePredicateValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache)
                            : False,
                        False);
                case DP_OP_REGEX_MATCH:
                case DP_OP_REGEX_NMATCH:
                    return evalRegexPredicateValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache),
                        arg.args.size() > 2
                            ? evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache)
                            : (),
                        op == DP_OP_REGEX_NMATCH);
                case DP_OP_TO_LOWER: {
                    softstring value = evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
                    return value.lwr();
                }
                case DP_OP_TO_UPPER: {
                    softstring value = evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache);
                    return value.upr();
                }
                case DP_FUNC_COALESCE:
                    foreach auto sub_arg in (arg.args) {
                        auto value = evalBufferExpressionValueAt(records, sub_arg, row, \column_cache);
                        if (exists value && value !== NULL) {
                            return value;
                        }
                    }
                    return NOTHING;
                case DP_FUNC_NULLIF:
                    return dp_nullif(evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache));
                case DP_FUNC_CONCAT:
                    return concatValues(evalBufferExpressionValues(records, arg.args, row, \column_cache));
                case DP_OP_TERNARY:
                    return valueTruthy(evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache))
                        ? evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache)
                        : evalBufferExpressionValueAt(records, arg.args[2], row, \column_cache);
                case DP_FUNC_INDEX:
                    return applyIndexAccessorValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValueAt(records, arg.args[1], row, \column_cache));
                case DP_FUNC_SLICE:
                    return applySliceAccessorValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValues(records, arg.args[1..], row, \column_cache));
                case DP_FUNC_KEY:
                    return applyKeyAccessorValue(
                        evalBufferExpressionValueAt(records, arg.args[0], row, \column_cache),
                        evalBufferExpressionValues(records, arg.args[1..], row, \column_cache));
            }
        }

        return unwrapComparisonValue(arg);
    }

    #! Evaluates a list of ColumnarResult expression arguments for one row
    private static list<auto> evalBufferExpressionValues(auto records, list<auto> args, int row,
            reference<hash<auto>> column_cache) {
        list<auto> values = ();
        foreach auto arg in (args) {
            push values, evalBufferExpressionValueAt(records, arg, row, \column_cache);
        }
        return values;
    }

    #! Returns one cached ColumnarResult column value for expression evaluation
    private static auto getBufferColumnValueAt(auto records, string field, int row,
            reference<hash<auto>> column_cache) {
        if (!column_cache.hasKey(field)) {
            hash<auto> info;
            info.values = records.getColumn(field);
            *hash<auto> schema = getColumnarResultFieldSchema(records, field);
            if (isDenseTemporalSchema(schema)) {
                info.schema = schema;
            }
            column_cache{field} = info;
        }
        hash<auto> info = column_cache{field};
        auto value = info.values[row];
        if (info.hasKey("schema")) {
            return makeColumnarTemporalDate(value, info.schema);
        }
        return value;
    }

    #! Converts a dense temporal ColumnarResult row value back to Qore date semantics
    private static auto makeColumnarTemporalDate(auto value, hash<auto> schema) {
        if (!exists value || value.typeCode() == NT_NULL) {
            return value;
        }

        int seconds = value / 1000000;
        int microseconds = value % 1000000;
        if (microseconds < 0) {
            microseconds += 1000000;
            --seconds;
        }
        if (schema.kind == "duration") {
            return Qore::seconds(seconds) + Qore::microseconds(microseconds);
        }
        return localtime(seconds, microseconds);
    }

    #! Compares a vector against a scalar and returns a dense boolean mask
    private static *auto compareVectorToMask(auto vector, string op, auto value, bool by_value) {
        # text is compared with numbers as the number that it stands for: it is converted once
        *hash<auto> numbers;
        if (value.typeCode() == NT_STRING && isNativeBufferComparisonOperator(op)
                && (by_value || vector.typeCode() == NT_LIST)) {
            numbers = dp_text_numbers(value);
            if (numbers && vector.typeCode() == NT_BUFFER) {
                value = isDecimalOperand(vector) ? numbers.exact : getColumnNumber(numbers, isFloatBuffer(vector));
                numbers = NOTHING;
                by_value = False;
            }
        }
        # a column of texts that are all short numbers is converted to a column of floats
        if (by_value && isNativeBufferComparisonOperator(op) && isFloatValue(value)) {
            list<auto> texts = vector.typeCode() == NT_LIST ? vector : vector.toList();
            *auto floats = getShortNumbers(texts);
            if (exists floats) {
                vector = floats;
                value = value.toFloat();
                by_value = False;
            } else {
                vector = texts;
            }
        }
        # A missing decimal or float has DPQL null semantics even for !=. A native comparison would leave
        # a missing bit in the result and could not supply a boolean DataFrame row mask.
        if (vector.typeCode() == NT_BUFFER && isNativeBufferComparisonOperator(op)
                && exists value && value.typeCode() != NT_NULL && value.typeCode() != NT_NUMBER
                && !inlist(vector.fullType(), ("buffer<*decimal128>", "buffer<*float64>"))
                && !(value.typeCode() == NT_FLOAT && isDecimalOperand(vector))
                && !by_value) {
            switch (op) {
                case DP_SEARCH_OP_EQ:
                    return vector == value;
                case DP_SEARCH_OP_NE:
                    return vector != value;
                case DP_SEARCH_OP_GT:
                    return vector > value;
                case DP_SEARCH_OP_GE:
                    return vector >= value;
                case DP_SEARCH_OP_LT:
                    return vector < value;
                case DP_SEARCH_OP_LE:
                    return vector <= value;
            }
        }

        if (vector.typeCode() != NT_BUFFER && vector.typeCode() != NT_LIST) {
            return;
        }
        if (isNativeBufferComparisonOperator(op) && isFloatValue(value)
                && (by_value || (vector.typeCode() == NT_LIST && vector[0].typeCode() == NT_STRING))) {
            return new buffer<bool>(compareTextsToNumber(
                vector.typeCode() == NT_LIST ? vector : vector.toList(), op, value));
        }
        list<bool> mask = ();
        foreach auto raw in (vector) {
            auto operand = value;
            if (numbers) {
                switch (raw.typeCode()) {
                    case NT_INT:
                    case NT_NUMBER:
                        operand = numbers.exact;
                        break;
                    case NT_FLOAT:
                        operand = numbers.floating;
                        break;
                }
            }
            push mask, compareScalar(raw, op, operand);
        }
        return new buffer<bool>(mask);
    }

    #! Returns @ref True for a number that is the same number as a float
    private static bool isFloatValue(auto value) {
        switch (value.typeCode()) {
            case NT_INT:
                return value < MaxFloatInt && value > -MaxFloatInt;
            case NT_FLOAT:
                # not for NaN and infinite values
                return value - value == 0.0;
        }
        return False;
    }

    #! Returns a column of texts as a buffer of floats if each of them is a short number, otherwise @ref nothing
    /** The texts are checked together, as a check of each text costs many times more than the comparison.  They are
        joined with a line feed, which is in no number, and the pattern looks for one that is not a short number, as
        dp_text_numbers() takes it.  A text with a line feed gives more parts than there are texts.  A missing value is
        joined as an empty string, which is no number.

        @param values the texts; a value can be missing
    */
    private:internal static *auto getShortNumbers(list<auto> values) {
        for (int i = 0; i < values.size(); i += TextCheckSize) {
            list<auto> part = values[i..(min(i + TextCheckSize, values.size()) - 1)];
            string text = part.join(TextSeparator);
            if (!text.isEncodingValid()
                || text =~ /(?:\A|\n)(?!(?=[^\n]{1,15}(?:\n|\z))[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:\n|\z))/
                || text.split(TextSeparator).size() != part.size()) {
                return;
            }
        }
        list<softfloat> floats = values;
        return new buffer<float64>(floats);
    }

    #! Returns the values with each short text that is a number as a float; all other values are returned unchanged
    /** This is the text that dp_text_numbers() takes as short text.  It has up to 15 digits, so different numbers are
        different floats in the same order, and a comparison with a float, or with an integer that a float holds, has
        the result of the exact comparison.  All checks are in one expression, as a call for each value costs more than
        the check.
    */
    private static list<auto> getTextsAsFloats(list<auto> values) {
        return map $1.typeCode() == NT_STRING && $1.size() <= 15 && $1.isEncodingValid()
            && $1 =~ /^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)\z/ ? float($1) : $1, values;
    }

    #! Compares texts with one number, and returns the result for each text
    /** @param values the texts; other values in the list are compared as well
        @param op one of the operators of isNativeBufferComparisonOperator()
        @param value a number for which isFloatValue() returns @ref True
    */
    private static list<bool> compareTextsToNumber(list<auto> values, string op, auto value) {
        float n = value.toFloat();
        list<auto> floats = getTextsAsFloats(values);
        switch (op) {
            case DP_SEARCH_OP_EQ:
                return map $1.typeCode() == NT_FLOAT ? $1 == n : compareScalar($1, op, value), floats;
            case DP_SEARCH_OP_NE:
                return map $1.typeCode() == NT_FLOAT ? $1 != n : compareScalar($1, op, value), floats;
            case DP_SEARCH_OP_GT:
                return map $1.typeCode() == NT_FLOAT ? $1 > n : compareScalar($1, op, value), floats;
            case DP_SEARCH_OP_GE:
                return map $1.typeCode() == NT_FLOAT ? $1 >= n : compareScalar($1, op, value), floats;
            case DP_SEARCH_OP_LT:
                return map $1.typeCode() == NT_FLOAT ? $1 < n : compareScalar($1, op, value), floats;
        }
        return map $1.typeCode() == NT_FLOAT ? $1 <= n : compareScalar($1, op, value), floats;
    }

    #! Compares two vectors and returns a dense boolean mask
    private static *auto compareVectorsToMask(auto lhs, string op, auto rhs, bool by_value) {
        if (lhs.typeCode() == NT_BUFFER && rhs.typeCode() == NT_BUFFER
                && isNativeBufferComparisonOperator(op)
                && !inlist(lhs.fullType(), ("buffer<*decimal128>", "buffer<*float64>"))
                && !inlist(rhs.fullType(), ("buffer<*decimal128>", "buffer<*float64>"))
                && !(isDecimalOperand(lhs) && isFloatBuffer(rhs))
                && !(isDecimalOperand(rhs) && isFloatBuffer(lhs))
                && !by_value) {
            switch (op) {
                case DP_SEARCH_OP_EQ:
                    return lhs == rhs;
                case DP_SEARCH_OP_NE:
                    return lhs != rhs;
                case DP_SEARCH_OP_GT:
                    return lhs > rhs;
                case DP_SEARCH_OP_GE:
                    return lhs >= rhs;
                case DP_SEARCH_OP_LT:
                    return lhs < rhs;
                case DP_SEARCH_OP_LE:
                    return lhs <= rhs;
            }
        }

        if ((lhs.typeCode() != NT_BUFFER && lhs.typeCode() != NT_LIST)
                || (rhs.typeCode() != NT_BUFFER && rhs.typeCode() != NT_LIST)) {
            return;
        }

        if (lhs.size() != rhs.size()) {
            throw "EXPRESSION-FILTER-ERROR", sprintf(
                "cannot compare expression vectors with different lengths: %d and %d", lhs.size(), rhs.size());
        }

        # an integer or a float is compared with short text as with a float; a decimal number needs the exact number
        if (by_value && isNativeBufferComparisonOperator(op) && !isDecimalOperand(lhs) && !isDecimalOperand(rhs)) {
            if (isText(lhs)) {
                lhs = getTextsAsFloats(lhs.toList());
            } else {
                rhs = getTextsAsFloats(rhs.toList());
            }
        }

        list<bool> mask = ();
        for (int i = 0; i < lhs.size(); ++i) {
            push mask, compareScalar(lhs[i], op, rhs[i]);
        }
        return new buffer<bool>(mask);
    }

    #! Converts a vector to a dense truthiness mask for a top-level truthiness test (\c has-value or a condition)
    private static *auto buildTruthyMaskFromVector(auto vector, string op) {
        if (vector.typeCode() != NT_BUFFER && vector.typeCode() != NT_LIST) {
            return;
        }
        list<bool> mask = ();
        foreach auto raw in (vector) {
            push mask, valueMatchesTruthyOp(raw, op);
        }
        return new buffer<bool>(mask);
    }

    #! Builds a DataFrame row mask for one string predicate that ColumnRef supports directly
    private static *auto buildDataFrameStringMask(auto df, auto value_expr, string op, auto value, bool ignore_case,
            *hash<auto> locale_options) {
        if (isTopLevelFieldReference(value_expr) && op != DP_OP_CONTAINS_ANY) {
            string field = value_expr.field;
            if (locale_options) {
                auto mask = buildLocaleStringPredicateMask(df.column(field).values(), op, value, locale_options);
                return makeDataFrameRowMask(mask.toList());
            }

            if (ignore_case) {
                return buildDataFrameStringListMask(df, field, op, value, True);
            }

            switch (op) {
                case DP_OP_CONTAINS:
                    return df.column(field).compare("contains", value);
                case DP_OP_STARTS_WITH:
                    return df.column(field).compare("startswith", value);
                case DP_OP_ENDS_WITH:
                    return df.column(field).compare("endswith", value);
            }
            return;
        }

        hash<auto> column_cache;
        auto values = evalDataFrameExpressionAsList(df, value_expr, \column_cache);
        *auto mask = buildStringPredicateMask(values, op, value, ignore_case, locale_options);
        return exists mask ? makeDataFrameRowMaskFromMask(mask) : NOTHING;
    }

    #! Evaluates a supported DataFrame expression as a list without materializing row hashes
    private static list<auto> evalDataFrameExpressionAsList(auto df, auto arg,
            reference<hash<auto>> column_cache) {
        list<auto> values = ();
        int rows = df.shape().rows;
        for (int i = 0; i < rows; ++i) {
            push values, evalDataFrameExpressionValue(df, arg, i, \column_cache);
        }
        return values;
    }

    #! Builds a DataFrame row mask for one case-insensitive string predicate
    private static *auto buildDataFrameStringListMask(auto df, string field, string op, auto value, bool ignore_case) {
        list<bool> mask = ();
        foreach auto raw in (df.column(field).values()) {
            if (!exists raw || raw.typeCode() == NT_NULL) {
                push mask, False;
                continue;
            }
            softstring haystack = raw;
            if (ignore_case) {
                haystack = haystack.upr();
            }

            bool match;
            switch (op) {
                case DP_OP_CONTAINS:
                case DP_OP_STARTS_WITH:
                case DP_OP_ENDS_WITH: {
                    softstring needle = value;
                    if (ignore_case) {
                        needle = needle.upr();
                    }
                    if (op == DP_OP_CONTAINS) {
                        match = haystack.contains(needle);
                    } else if (op == DP_OP_STARTS_WITH) {
                        match = haystack.startsWith(needle);
                    } else {
                        match = haystack.endsWith(needle);
                    }
                    break;
                }
                case DP_OP_CONTAINS_ANY:
                    match = evalContainsAnyStringValue(haystack, value, ignore_case);
                    break;
                default:
                    return;
            }
            push mask, match;
        }
        return makeDataFrameRowMask(mask);
    }

    #! Builds a DataFrame row mask for one LIKE or regex predicate
    private static *auto buildDataFramePatternMask(auto df, auto value_expr, string pattern, int options,
            bool negated) {
        if (isTopLevelFieldReference(value_expr)) {
            return makeDataFrameRowMaskFromMask(
                buildPatternMask(df.column(value_expr.field).values(), pattern, options, negated));
        }

        hash<auto> column_cache;
        auto values = evalDataFrameExpressionAsList(df, value_expr, \column_cache);
        *auto mask = buildPatternMask(values, pattern, options, negated);
        return exists mask ? makeDataFrameRowMaskFromMask(mask) : NOTHING;
    }

    #! Creates a DataFrame RowMask without a compile-time dependency on the dataframe module
    private static auto makeDataFrameRowMask(list<bool> mask) {
        load_module("dataframe");
        return Class::forName("DataFrame::RowMask").newObject(mask);
    }

    #! Creates a DataFrame RowMask from a list<bool> or buffer<bool>
    private static auto makeDataFrameRowMaskFromMask(auto mask) {
        # the type of most masks says that each element has a value
        if (mask.typeCode() == NT_BUFFER && !mask.fullType().equalPartial("buffer<*")) {
            return makeDataFrameRowMask(mask.toList());
        }
        # an element without a value is a comparison with a missing value
        return makeDataFrameRowMask(map $1 ?? False, mask.typeCode() == NT_BUFFER ? mask.toList() : mask);
    }

    #! Builds a boolean buffer mask for one string predicate
    private static *auto buildBufferStringMask(auto records, auto value_expr, string op, auto value, bool ignore_case,
            *hash<auto> locale_options) {
        if (isTopLevelFieldReference(value_expr) && !locale_options && op != DP_OP_CONTAINS_ANY) {
            return records.stringPredicateMask(value_expr.field, op, value, ignore_case);
        }

        *hash<auto> vector = evalBufferExpressionValue(records, value_expr);
        if (!vector || !vector.vector) {
            return;
        }
        return buildStringPredicateMask(vector.value, op, value, ignore_case, locale_options);
    }

    #! Builds a boolean buffer mask for one string predicate over a vector
    private static *auto buildStringPredicateMask(auto values, string op, auto value, bool ignore_case,
            *hash<auto> locale_options) {
        if (values.typeCode() != NT_BUFFER && values.typeCode() != NT_LIST) {
            return;
        }

        if (locale_options) {
            return buildLocaleStringPredicateMask(values, op, value, locale_options);
        }

        list<bool> mask = ();
        foreach auto raw in (values) {
            if (!exists raw || raw.typeCode() == NT_NULL) {
                push mask, False;
                continue;
            }
            push mask, evalStringPredicateValue(raw, op, value, ignore_case);
        }
        return new buffer<bool>(mask);
    }

    #! Builds a locale-sensitive string predicate mask with an on-demand i18n dependency
    private static auto buildLocaleStringPredicateMask(auto values, string op, auto value,
            hash<auto> locale_options) {
        try {
            load_module("i18n");
        } catch (hash<ExceptionInfo> ex) {
            throw dp_is_ended_error(ex.err) ? ex.err : "EXPRESSION-FILTER-ERROR", sprintf(
                "locale-sensitive string predicate %y requires the i18n module; failed to load it: %s: %s",
                op, ex.err, ex.desc);
        }
        if (op != DP_OP_CONTAINS_ANY) {
            softstring needle = value;
            return call_function_args("I18n::string_predicate_mask",
                (values, op, string(needle), string(locale_options.locale), locale_options));
        }

        list<bool> mask = ();
        foreach auto raw in (values) {
            if (!exists raw || raw.typeCode() == NT_NULL) {
                push mask, False;
                continue;
            }
            push mask, evalContainsAnyStringValue(raw, value, False, locale_options);
        }
        return new buffer<bool>(mask);
    }

    #! Builds a boolean buffer mask for one LIKE or regex predicate
    private static *auto buildBufferPatternMask(auto records, auto value_expr, string pattern, int options,
            bool negated) {
        *hash<auto> vector = evalBufferExpressionValue(records, value_expr);
        if (!vector || !vector.vector) {
            return;
        }
        return buildPatternMask(vector.value, pattern, options, negated);
    }

    #! Builds a boolean buffer mask for one LIKE or regex predicate over a vector
    private static *auto buildPatternMask(auto values, string pattern, int options, bool negated) {
        if (values.typeCode() != NT_BUFFER && values.typeCode() != NT_LIST) {
            return;
        }

        list<bool> mask = ();
        foreach auto raw in (values) {
            if (!exists raw || raw.typeCode() == NT_NULL) {
                push mask, negated;
                continue;
            }
            softstring value = raw;
            bool match = regex(value, pattern, options);
            push mask, negated ? !match : match;
        }
        return new buffer<bool>(mask);
    }

    #! Returns True if the value is True as a condition, with the same conversion as generic expression evaluation
    /** Generic evaluation converts a condition to a boolean value with the same rules as \c boolean() and
        \c toBool(), so for example the string \c "0" is @ref False
    */
    private static bool valueTruthy(auto value) {
        return value.toBool();
    }

    #! Returns True if the value has a value, with the same conversion as the generic \c has-value expression
    /** The generic \c has-value expression uses \c val(), so for example the string \c "0" has a value
    */
    private static bool valueHasValue(auto value) {
        if (!exists value || value === NULL) {
            return False;
        }
        return value.val();
    }

    #! Returns True if the value matches a top-level truthiness test: \c has-value or a condition
    private static bool valueMatchesTruthyOp(auto value, string op) {
        return op == DP_OP_HAS_VALUE ? valueHasValue(value) : valueTruthy(value);
    }

    #! Evaluates an IN or NOT IN predicate using scalar comparison semantics
    private static bool evalInPredicate(auto value, list<auto> raw_values, bool negated) {
        list<auto> values = ();
        if (raw_values.size() == 1 && raw_values[0].typeCode() == NT_LIST) {
            values = raw_values[0];
        } else {
            values = raw_values;
        }
        bool matched = False;
        foreach auto candidate in (values) {
            if (compareScalar(value, DP_SEARCH_OP_EQ, candidate)) {
                matched = True;
                break;
            }
        }
        return negated ? !matched : matched;
    }

    #! Evaluates a scalar string predicate
    private static bool evalStringPredicateValue(auto raw, string op, auto value, auto options,
            *hash<auto> locale_options) {
        if (!exists raw || raw.typeCode() == NT_NULL) {
            return False;
        }
        if (!locale_options) {
            locale_options = getLocaleStringPredicateOptions(options, op);
        }
        if (locale_options) {
            if (op == DP_OP_CONTAINS_ANY) {
                return evalContainsAnyStringValue(raw, value, False, locale_options);
            }
            return dp_eval_locale_string_predicate(raw, op, value, locale_options);
        }
        if (op == DP_OP_CONTAINS_ANY) {
            return evalContainsAnyStringValue(raw, value, options ? True : False);
        }

        softstring haystack = raw;
        softstring needle = value;
        if (options) {
            haystack = haystack.upr();
            needle = needle.upr();
        }

        bool match;
        switch (op) {
            case DP_OP_CONTAINS:
                match = haystack.contains(needle);
                break;
            case DP_OP_STARTS_WITH:
                match = haystack.startsWith(needle);
                break;
            case DP_OP_ENDS_WITH:
                match = haystack.endsWith(needle);
                break;
            default:
                throw "EXPRESSION-FILTER-ERROR", sprintf("unsupported string predicate operator %y", op);
        }
        return match;
    }

    #! Evaluates a contains-any string predicate
    private static bool evalContainsAnyStringValue(auto raw, auto values, bool ignore_case,
            *hash<auto> locale_options) {
        if (!exists raw || raw.typeCode() == NT_NULL) {
            return False;
        }

        softstring haystack = raw;
        if (ignore_case && !locale_options) {
            haystack = haystack.upr();
        }
        list<auto> needles = normalizeAnyValueList(values);
        foreach softstring needle in (needles) {
            if (locale_options) {
                if (dp_eval_locale_string_predicate(haystack, DP_OP_CONTAINS, needle, locale_options)) {
                    return True;
                }
                continue;
            }
            if (ignore_case) {
                needle = needle.upr();
            }
            if (haystack.contains(needle)) {
                return True;
            }
        }
        return False;
    }

    #! Separates contains-any values from optional bool/locale options
    private static hash<auto> splitContainsAnyArguments(list<auto> raw_args) {
        auto options = False;
        int end = raw_args.size();
        if (end > 1) {
            auto tail = raw_args[end - 1];
            if (tail.typeCode() == NT_BOOLEAN || tail.typeCode() == NT_HASH) {
                options = tail;
                --end;
            }
        }

        list<auto> value_args = ();
        for (int i = 0; i < end; ++i) {
            push value_args, raw_args[i];
        }
        return {"values": flattenAnyArgumentList(value_args), "options": options};
    }

    #! Normalizes a single value or list value into a list
    private static list<auto> normalizeAnyValueList(auto values) {
        if (values.typeCode() == NT_LIST) {
            return values;
        }
        return (values,);
    }

    #! Normalizes varargs or one list argument into a list
    private static list<auto> flattenAnyArgumentList(list<auto> values) {
        if (values.size() == 1) {
            return normalizeAnyValueList(values[0]);
        }
        return values;
    }

    #! Evaluates a list contains predicate
    private static bool evalListContainsValue(auto raw, auto value) {
        softlist<auto> list_value = raw;
        return inlist(value, list_value);
    }

    #! Evaluates a list contains-any predicate
    private static bool evalListContainsAnyValue(auto raw, auto values) {
        softlist<auto> list_value = raw;
        list<auto> search_values = values.typeCode() == NT_LIST ? flattenAnyArgumentList(values)
            : normalizeAnyValueList(values);
        return any list_value.contains($1), search_values;
    }

    #! Evaluates a scalar LIKE predicate
    private static bool evalLikePredicateValue(auto raw, auto pattern, auto ignore_case, bool negated) {
        return evalRegexPredicateValue(raw, dp_get_like_regex(pattern),
            ("RE_DotAll", "RE_DollarEndOnly") + (ignore_case ? ("i",) : ()), negated);
    }

    #! Evaluates a scalar regex predicate
    private static bool evalRegexPredicateValue(auto raw, auto pattern, auto flags, bool negated) {
        if (!exists raw || raw.typeCode() == NT_NULL) {
            return negated;
        }
        int opts = 0;
        # there is no option if the third argument is missing or is an empty list
        if (flags.typeCode() == NT_LIST && flags.size()) {
            opts = foldl $1 | $2, (map RegexOpts{$1}, flags);
        }
        softstring value = raw;
        bool match = regex(value, pattern, opts);
        return negated ? !match : match;
    }

    #! Applies index accessor semantics without materializing row hashes
    private static auto applyIndexAccessorValue(auto value, int index) {
        if (value.typeCode() == NT_STRING) {
            int len = value.length();
            int idx = index >= 0 ? index : len + index;
            return idx < 0 || idx >= len ? NOTHING : substr(value, idx, 1);
        }
        if (value.typeCode() != NT_LIST) {
            throw "INVALID-OPERATION", sprintf("index accessor [%d] applied to value of "
                "type %y; expected list or string", index, value.fullType());
        }
        int len = value.size();
        int idx = index >= 0 ? index : len + index;
        return idx < 0 || idx >= len ? NOTHING : value[idx];
    }

    #! Applies slice accessor semantics without materializing row hashes
    private static auto applySliceAccessorValue(auto value, list<auto> items) {
        if (value.typeCode() != NT_LIST) {
            throw "INVALID-OPERATION", sprintf("slice accessor applied to non-list value of type %y",
                value.fullType());
        }
        int len = value.size();
        list<auto> result = ();
        foreach auto item in (items) {
            if (item.typeCode() == NT_HASH) {
                hash<auto> range = item;
                int start = exists range.start ? (range.start >= 0 ? range.start : len + range.start) : 0;
                int end = exists range.end ? (range.end >= 0 ? range.end : len + range.end) : len - 1;
                if (start < 0) start = 0;
                if (end >= len) end = len - 1;
                for (int j = start; j <= end; ++j) {
                    push result, value[j];
                }
            } else {
                int idx = item >= 0 ? item : len + item;
                if (idx >= 0 && idx < len) {
                    push result, value[idx];
                }
            }
        }
        return result;
    }

    #! Applies key accessor semantics without materializing row hashes
    private static auto applyKeyAccessorValue(auto value, list<auto> key_args) {
        list<string> key_list = ();
        foreach auto key in (key_args) {
            push key_list, key;
        }
        return AbstractDataProvider::applyKeyAccessorImpl(value, key_list);
    }

    #! Compares scalar values using DataProvider comparison semantics
    private static bool compareScalar(auto lhs, string op, auto rhs) {
        bool lhs_null = !exists lhs || lhs === NULL;
        bool rhs_null = !exists rhs || rhs === NULL;
        if (lhs_null) {
            return op == DP_SEARCH_OP_EQ ? rhs_null
                : (op == DP_SEARCH_OP_NE ? !rhs_null
                : (op == DP_OP_ABSOLUTE_EQ ? rhs_null
                : (op == DP_OP_ABSOLUTE_NE ? !rhs_null : False)));
        }
        if (rhs_null) {
            return op == DP_SEARCH_OP_EQ ? False
                : (op == DP_SEARCH_OP_NE ? True
                : (op == DP_OP_ABSOLUTE_EQ ? False
                : (op == DP_OP_ABSOLUTE_NE ? True : False)));
        }

        switch (op) {
            case DP_SEARCH_OP_EQ:
                return dp_eq(lhs, rhs);
            case DP_SEARCH_OP_NE:
                return !dp_eq(lhs, rhs);
            case DP_OP_ABSOLUTE_EQ:
                return lhs === rhs;
            case DP_OP_ABSOLUTE_NE:
                return lhs !== rhs;
            case DP_SEARCH_OP_GT:
                return dp_gt(lhs, rhs);
            case DP_SEARCH_OP_GE:
                return dp_ge(lhs, rhs);
            case DP_SEARCH_OP_LT:
                return dp_lt(lhs, rhs);
            case DP_SEARCH_OP_LE:
                return dp_le(lhs, rhs);
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used for a scalar comparison", op);
    }

    #! Applies one arithmetic operator to two values
    private static auto applyArithmetic(string op, auto lhs, auto rhs) {
        switch (op) {
            case DP_OP_PLUS:
                return dp_add(lhs, rhs);
            case DP_OP_MINUS:
                return dp_sub(lhs, rhs);
            case DP_OP_MULT:
                return dp_mul(lhs, rhs);
            case DP_OP_DIV:
                return dp_div(lhs, rhs);
            case DP_OP_MOD:
                return dp_mod(lhs, rhs);
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used for arithmetic", op);
    }

    #! Applies one numeric DPQL function to a value
    private static auto applyNumericFunction(string op, auto value, int precision) {
        switch (op) {
            case DP_FUNC_ABS:
                return abs(value);
            case DP_FUNC_ROUND:
                return round(value, precision);
            case DP_FUNC_FLOOR:
                return int(floor(value));
            case DP_FUNC_CEIL:
                return int(ceil(value));
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used as a numeric function", op);
    }

    #! Applies one trimming DPQL function to a value
    private static string applyTrimFunction(string op, auto value, *string chars) {
        string text = value;
        switch (op) {
            case DP_FUNC_TRIM:
                return trim(text, chars);
            case DP_FUNC_LTRIM:
                return ltrim(text, chars);
            case DP_FUNC_RTRIM:
                return rtrim(text, chars);
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used as a trim function", op);
    }

    #! Applies one date-part DPQL function to a date value
    private static int applyDatePartFunction(string op, date value) {
        switch (op) {
            case DP_FUNC_GET_YEAR:
                return get_years(value);
            case DP_FUNC_GET_MONTH:
                return get_months(value);
            case DP_FUNC_GET_DAY:
                return get_days(value);
            case DP_FUNC_GET_HOUR:
                return get_hours(value);
            case DP_FUNC_GET_MINUTE:
                return get_minutes(value);
            case DP_FUNC_GET_SECOND:
                return get_seconds(value);
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used as a date-part function", op);
    }

    #! Applies one scalar relative date/time DPQL function
    private static date applyDateDurationFunction(string op, int value) {
        switch (op) {
            case DP_FUNC_YEARS:
                return Qore::months(value * 12);
            case DP_FUNC_MONTHS:
                return Qore::months(value);
            case DP_FUNC_WEEKS:
                return Qore::days(value * 7);
            case DP_FUNC_DAYS:
                return Qore::days(value);
            case DP_FUNC_HOURS:
                return Qore::hours(value);
            case DP_FUNC_MINUTES:
                return Qore::minutes(value);
            case DP_FUNC_SECONDS:
                return Qore::seconds(value);
            case DP_FUNC_MILLISECONDS:
                return Qore::milliseconds(value);
            case DP_FUNC_MICROSECONDS:
                return Qore::microseconds(value);
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("operator %y cannot be used as a date duration function", op);
    }

    #! Concatenates expression values with DPQL concat() semantics
    private static string concatValues(list<auto> values) {
        string result;
        foreach auto value in (values) {
            result += string(value);
        }
        return result;
    }

    #! Returns True if the operator is arithmetic and can be evaluated column-wise
    private static bool isArithmeticOperator(string op) {
        switch (op) {
            case DP_OP_PLUS:
            case DP_OP_MINUS:
            case DP_OP_MULT:
            case DP_OP_DIV:
            case DP_OP_MOD:
                return True;
        }
        return False;
    }

    #! Returns True if the operator is a numeric DPQL function that can be evaluated column-wise
    private static bool isNumericFunction(string op) {
        switch (op) {
            case DP_FUNC_ABS:
            case DP_FUNC_ROUND:
            case DP_FUNC_FLOOR:
            case DP_FUNC_CEIL:
                return True;
        }
        return False;
    }

    #! Returns True if the operator is a trimming DPQL function that can be evaluated column-wise
    private static bool isTrimFunction(string op) {
        switch (op) {
            case DP_FUNC_TRIM:
            case DP_FUNC_LTRIM:
            case DP_FUNC_RTRIM:
                return True;
        }
        return False;
    }

    #! Returns True if the operator extracts a date/time part from one value
    private static bool isDatePartFunction(string op) {
        switch (op) {
            case DP_FUNC_GET_YEAR:
            case DP_FUNC_GET_MONTH:
            case DP_FUNC_GET_DAY:
            case DP_FUNC_GET_HOUR:
            case DP_FUNC_GET_MINUTE:
            case DP_FUNC_GET_SECOND:
                return True;
        }
        return False;
    }

    #! Returns True if the operator can be evaluated by native buffer comparisons
    private static bool isNativeBufferComparisonOperator(string op) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                return True;
        }
        return False;
    }

    #! Returns the field name for a unary null-check expression, if supported
    private static *string getNullCheckField(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (op != DP_OP_IS_NULL && op != DP_OP_IS_NOT_NULL) {
            return;
        }
        if (args.size() != 1 || !isTopLevelFieldReference(args[0].arg)) {
            return;
        }
        string field = args[0].arg.field;
        return field;
    }

    #! Returns vectorizable inRange-expression information, if supported
    private static *hash<auto> getRangeComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (op != DP_OP_RANGE || args.size() != 3 || !isVectorizableValueArg(args[0])
                || !isScalarComparisonArg(args[1]) || !isScalarComparisonArg(args[2])) {
            return;
        }
        return {
            "expr": args[0].arg,
            "low": unwrapComparisonValue(args[1].arg),
            "high": unwrapComparisonValue(args[2].arg),
        };
    }

    #! Returns vectorizable between-expression information, if supported
    private static *hash<auto> getBetweenComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (op != DP_SEARCH_OP_BETWEEN || args.size() != 3
                || !isVectorizableValueArg(args[0])
                || !isScalarComparisonArg(args[1]) || !isScalarComparisonArg(args[2])) {
            return;
        }
        return {
            "expr": args[0].arg,
            "low": unwrapComparisonValue(args[1].arg),
            "high": unwrapComparisonValue(args[2].arg),
        };
    }

    #! Returns vectorizable in/not-in expression information, if supported
    private static *hash<auto> getInComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if ((op != DP_SEARCH_OP_IN && op != DP_OP_NOT_IN) || args.size() < 2
                || !isVectorizableValueArg(args[0])) {
            return;
        }

        list<auto> values();
        if (args.size() == 2) {
            auto arg = unwrapComparisonValue(args[1].arg);
            if (arg.typeCode() == NT_LIST) {
                foreach auto value in (arg) {
                    if (value.typeCode() == NT_HASH && !isScalarComparisonArg(new ColumnarArgument(value))) {
                        return;
                    }
                    push values, unwrapComparisonValue(value);
                }
            } else {
                if (!isScalarComparisonArg(args[1])) {
                    return;
                }
                push values, arg;
            }
        } else {
            for (int i = 1; i < args.size(); ++i) {
                if (!isScalarComparisonArg(args[i])) {
                    return;
                }
                push values, unwrapComparisonValue(args[i].arg);
            }
        }
        return {
            "expr": args[0].arg,
            "values": values,
            "negated": op == DP_OP_NOT_IN,
        };
    }

    #! Returns vectorizable string predicate information, if supported
    private static *hash<auto> getStringPredicate(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (op != DP_OP_CONTAINS && op != DP_OP_CONTAINS_ANY && op != DP_OP_STARTS_WITH
                && op != DP_OP_ENDS_WITH) {
            return;
        }
        if (args.size() < 2 || !isVectorizableValueArg(args[0])) {
            return;
        }

        if (op == DP_OP_CONTAINS_ANY) {
            list<auto> raw_args = ();
            for (int i = 1; i < args.size(); ++i) {
                if (!isScalarComparisonArg(args[i])) {
                    return;
                }
                push raw_args, unwrapComparisonValue(args[i].arg);
            }
            hash<auto> parsed_args = splitContainsAnyArguments(raw_args);
            *hash<auto> locale_options = getLocaleStringPredicateOptions(parsed_args.options, op);
            bool ignore_case = locale_options ? False : (parsed_args.options ? True : False);
            auto value_expr = args[0].arg;
            *string case_folded_field = getCaseFoldedTopLevelField(value_expr);
            if (case_folded_field && !locale_options) {
                value_expr = <DataProviderFieldReference>{"field": case_folded_field};
                ignore_case = True;
            }
            return {
                "expr": value_expr,
                "op": op,
                "value": parsed_args.values,
                "ignore_case": ignore_case,
                "locale_options": locale_options,
            };
        }

        if (args.size() > 3 || !isScalarComparisonArg(args[1])) {
            return;
        }

        bool ignore_case = False;
        *hash<auto> locale_options;
        if (args.size() == 3) {
            if (!isScalarComparisonArg(args[2])) {
                return;
            }
            auto options = unwrapComparisonValue(args[2].arg);
            locale_options = getLocaleStringPredicateOptions(options, op);
            if (!locale_options) {
                ignore_case = options ? True : False;
            }
        }

        auto value_expr = args[0].arg;
        *string case_folded_field = getCaseFoldedTopLevelField(value_expr);
        if (case_folded_field && !locale_options) {
            value_expr = <DataProviderFieldReference>{"field": case_folded_field};
            ignore_case = True;
        }

        return {
            "expr": value_expr,
            "op": op,
            "value": unwrapComparisonValue(args[1].arg),
            "ignore_case": ignore_case,
            "locale_options": locale_options,
        };
    }

    #! Returns validated locale options for string predicates, if supplied
    private static *hash<auto> getLocaleStringPredicateOptions(auto value, string op) {
        if (!exists value || value.typeCode() != NT_HASH) {
            return;
        }
        if (!value.hasKey("locale") || !exists value.locale || value.locale.typeCode() != NT_STRING) {
            throw "EXPRESSION-FILTER-ERROR", sprintf(
                "third argument to %y must be a bool ignore-case flag or a locale options hash with a string "
                "`locale` key; got %y", op, value);
        }
        return value;
    }

    #! Returns the field name for lwr(\@field) or upr(\@field), when this can be handled as ignore-case matching
    private static *string getCaseFoldedTopLevelField(auto arg) {
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return;
        }

        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        if (op != DP_OP_TO_LOWER && op != DP_OP_TO_UPPER) {
            return;
        }
        if (arg.args.size() != 1 || !isTopLevelFieldReference(arg.args[0])) {
            return;
        }
        return arg.args[0].field;
    }

    #! Returns vectorizable pattern predicate information, if supported by BufferColumns
    private static *hash<auto> getPatternPredicate(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (op == DP_OP_LIKE) {
            if (args.size() < 2 || args.size() > 3 || !isVectorizableValueArg(args[0])
                    || !isScalarComparisonArg(args[1])) {
                return;
            }
            bool ignore_case = False;
            if (args.size() == 3) {
                if (!isScalarComparisonArg(args[2])) {
                    return;
                }
                ignore_case = unwrapComparisonValue(args[2].arg) ? True : False;
            }
            auto value_expr = args[0].arg;
            *string case_folded_field = getCaseFoldedTopLevelField(value_expr);
            if (case_folded_field) {
                value_expr = <DataProviderFieldReference>{"field": case_folded_field};
                ignore_case = True;
            }
            string pattern = unwrapComparisonValue(args[1].arg);
            return {
                "expr": value_expr,
                "pattern": dp_get_like_regex(pattern),
                "options": DpLikeRegexOptions | (ignore_case ? RE_Caseless : 0),
                "negated": False,
            };
        }

        if (op == DP_OP_REGEX_MATCH || op == DP_OP_REGEX_NMATCH) {
            if (args.size() < 2 || args.size() > 3 || !isVectorizableValueArg(args[0])
                    || !isScalarComparisonArg(args[1])) {
                return;
            }
            int opts = 0;
            if (args.size() == 3) {
                auto flags = unwrapComparisonValue(args[2].arg);
                if (flags.typeCode() != NT_LIST) {
                    return;
                }
                if (flags.size()) {
                    opts = foldl $1 | $2, (map RegexOpts{$1}, flags);
                }
            }
            return {
                "expr": args[0].arg,
                "pattern": unwrapComparisonValue(args[1].arg),
                "options": opts,
                "negated": op == DP_OP_REGEX_NMATCH,
            };
        }

        return;
    }

    #! Returns vectorizable computed comparison information, if supported
    private static *hash<auto> getComputedComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (!isComparisonOperator(op) || args.size() != 2) {
            return;
        }

        ColumnarArgument lhs = args[0];
        ColumnarArgument rhs = args[1];
        if (isVectorizableValueArg(lhs) && isScalarComparisonArg(rhs)) {
            return {"expr": lhs.arg, "op": op, "value": unwrapComparisonValue(rhs.arg)};
        }
        if (isVectorizableValueArg(rhs) && isScalarComparisonArg(lhs)) {
            *string inverted_op = invertComparisonOperator(op);
            if (!inverted_op) {
                return;
            }
            return {"expr": rhs.arg, "op": inverted_op, "value": unwrapComparisonValue(lhs.arg)};
        }
        return;
    }

    #! Returns vectorizable expression-to-expression comparison information, if supported
    private static *hash<auto> getVectorComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (!isComparisonOperator(op) || args.size() != 2) {
            return;
        }

        ColumnarArgument lhs = args[0];
        ColumnarArgument rhs = args[1];
        if (isVectorizableValueArg(lhs) && isVectorizableValueArg(rhs)) {
            return {"lhs": lhs.arg, "op": op, "rhs": rhs.arg};
        }
        return;
    }

    #! Returns True if the operator is a scalar comparison operator
    private static bool isComparisonOperator(string op) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_OP_ABSOLUTE_EQ:
            case DP_OP_ABSOLUTE_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                return True;
        }
        return False;
    }

    #! Returns vectorizable DataFrame comparison information, if supported
    private static *hash<auto> getDataFrameComparison(ColumnarArgument expr, string op) {
        list<ColumnarArgument> args = expr.getArgs();
        if (args.size() != 2) {
            return;
        }

        ColumnarArgument lhs = args[0];
        ColumnarArgument rhs = args[1];
        if (isTopLevelFieldReference(lhs.arg) && isScalarComparisonArg(rhs)) {
            return {"field": lhs.arg.field, "op": op, "value": unwrapComparisonValue(rhs.arg)};
        }
        if (isTopLevelFieldReference(rhs.arg) && isScalarComparisonArg(lhs)) {
            *string inverted_op = invertComparisonOperator(op);
            if (!inverted_op) {
                return;
            }
            return {"field": rhs.arg.field, "op": inverted_op, "value": unwrapComparisonValue(lhs.arg)};
        }
        return;
    }

    #! Returns True if the argument can be evaluated column-wise
    private static bool isVectorizableValueArg(ColumnarArgument arg) {
        if (!exists arg.vector_value) {
            arg.vector_value = findVectorizableValueArg(arg);
        }
        return arg.vector_value;
    }

    #! Finds out if the argument can be evaluated column-wise
    private static bool findVectorizableValueArg(ColumnarArgument arg) {
        if (isTopLevelFieldReference(arg.arg)) {
            return True;
        }
        if (!(arg.arg instanceof hash<DataProviderExpression>)) {
            return False;
        }

        string op = OperatorAliasMap{arg.arg.exp} ?? arg.arg.exp;
        list<ColumnarArgument> args = arg.getArgs();
        switch (op) {
            case DP_EXPR_VALUE:
                return args.size() == 1 && isVectorizableValueArg(args[0]);
            case DP_OP_TO_LOWER:
            case DP_OP_TO_UPPER:
                return args.size() == 1 && isVectorizableValueArg(args[0]);
            case DP_FUNC_ABS:
            case DP_FUNC_FLOOR:
            case DP_FUNC_CEIL:
                return args.size() == 1 && isVectorizableValueArg(args[0]);
            case DP_FUNC_ROUND:
                return args.size() >= 1 && args.size() <= 2
                    && isVectorizableValueArg(args[0])
                    && (args.size() == 1 || isScalarComparisonArg(args[1]));
            case DP_FUNC_TRIM:
            case DP_FUNC_LTRIM:
            case DP_FUNC_RTRIM:
                return args.size() >= 1 && args.size() <= 2
                    && isVectorizableValueArg(args[0])
                    && (args.size() == 1 || isScalarComparisonArg(args[1]));
            case DP_FUNC_GET_YEAR:
            case DP_FUNC_GET_MONTH:
            case DP_FUNC_GET_DAY:
            case DP_FUNC_GET_HOUR:
            case DP_FUNC_GET_MINUTE:
            case DP_FUNC_GET_SECOND:
                return args.size() == 1 && isVectorizableValueArg(args[0]);
            case DP_FUNC_COALESCE:
                return hasVectorizableValueArg(args);
            case DP_FUNC_NULLIF:
                return args.size() == 2 && allArgsVectorizableOrScalar(args)
                    && hasVectorizableRowDependentArg(args);
            case DP_FUNC_CONCAT:
                return args.size() >= 1 && allArgsVectorizableOrScalar(args)
                    && hasVectorizableRowDependentArg(args);
            case DP_FUNC_INDEX:
                return args.size() == 2 && isVectorizableValueArg(args[0])
                    && isScalarComparisonArg(args[1]);
            case DP_FUNC_SLICE:
            case DP_FUNC_KEY:
                return args.size() >= 2 && isVectorizableValueArg(args[0])
                    && allArgsScalar(args[1..]);
            case DP_OP_LIST_CONTAINS:
                return args.size() == 2 && isVectorizableValueArg(args[0])
                    && (isScalarComparisonArg(args[1]) || isVectorizableValueArg(args[1]));
            case DP_OP_LIST_CONTAINS_ANY:
                return args.size() >= 2 && isVectorizableValueArg(args[0])
                    && allArgsVectorizableOrScalar(args[1..]);
            case DP_OP_TERNARY:
                return args.size() == 3 && isVectorizablePredicateArg(args[0])
                    && isVectorizableValueOrPredicateArg(args[1])
                    && isVectorizableValueOrPredicateArg(args[2])
                    && hasVectorizableRowDependentArg(args);
        }

        if (isArithmeticOperator(op)) {
            return args.size() >= 2 && hasVectorizableValueArg(args)
                && allArgsVectorizableOrScalar(args);
        }
        return False;
    }

    #! Returns True if an argument can be evaluated as a column-wise predicate
    private static bool isVectorizablePredicateArg(ColumnarArgument arg) {
        if (!exists arg.vector_predicate) {
            arg.vector_predicate = findVectorizablePredicateArg(arg);
        }
        return arg.vector_predicate;
    }

    #! Finds out if an argument can be evaluated as a column-wise predicate
    private static bool findVectorizablePredicateArg(ColumnarArgument arg) {
        if (isTopLevelFieldReference(arg.arg) || isScalarComparisonArg(arg)) {
            return True;
        }
        if (!(arg.arg instanceof hash<DataProviderExpression>)) {
            return False;
        }

        string op = OperatorAliasMap{arg.arg.exp} ?? arg.arg.exp;
        list<ColumnarArgument> args = arg.getArgs();
        if (op == DP_OP_AND || op == DP_OP_OR) {
            foreach ColumnarArgument sub_arg in (args) {
                if (!isVectorizablePredicateArg(sub_arg)) {
                    return False;
                }
            }
            return args.size() > 0;
        }
        if (op == DP_SEARCH_OP_NOT) {
            return args.size() == 1 && isVectorizablePredicateArg(args[0]);
        }
        if (isComparisonOperator(op)) {
            return args.size() == 2
                && (isScalarComparisonArg(args[0]) || isVectorizableValueArg(args[0]))
                && (isScalarComparisonArg(args[1]) || isVectorizableValueArg(args[1]))
                && (isVectorizableValueArg(args[0]) || isVectorizableValueArg(args[1]));
        }
        if (getRangeComparison(arg, op) || getBetweenComparison(arg, op) || getInComparison(arg, op)
                || getStringPredicate(arg, op) || getPatternPredicate(arg, op)) {
            return True;
        }
        return isVectorizableValueArg(arg);
    }

    #! Returns True if an argument can be evaluated as a column-wise value or predicate
    private static bool isVectorizableValueOrPredicateArg(ColumnarArgument arg) {
        return isScalarComparisonArg(arg) || isVectorizableValueArg(arg) || isVectorizablePredicateArg(arg);
    }

    #! Returns True if any argument depends on row data
    private static bool hasVectorizableRowDependentArg(list<ColumnarArgument> args) {
        return any !isScalarComparisonArg($1) && (isVectorizableValueArg($1) || isVectorizablePredicateArg($1)), args;
    }

    #! Returns True if at least one expression argument is column-wise
    private static bool hasVectorizableValueArg(list<ColumnarArgument> args) {
        return any isVectorizableValueArg($1), args;
    }

    #! Returns True if all expression arguments are either scalar or supported column-wise values
    private static bool allArgsVectorizableOrScalar(list<ColumnarArgument> args) {
        return all isScalarComparisonArg($1) || isVectorizableValueArg($1), args;
    }

    #! Returns True if all arguments are scalar literal/accessor operands
    private static bool allArgsScalar(list<ColumnarArgument> args) {
        return all isScalarComparisonArg($1), args;
    }

    #! Returns True if the argument is a top-level field reference
    private static bool isTopLevelFieldReference(auto arg) {
        return arg instanceof hash<DataProviderFieldReference> && AbstractDataProvider::isPlainFieldPath(arg.field);
    }

    #! Returns the field name for a top-level field expression, including a value wrapper
    private static *string getTopLevelFieldReferenceName(auto arg) {
        if (isTopLevelFieldReference(arg)) {
            return arg.field;
        }
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return;
        }
        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        if (op == DP_EXPR_VALUE && arg.args.size() == 1) {
            return getTopLevelFieldReferenceName(arg.args[0]);
        }
        return;
    }

    #! Returns True if the argument can be used as a scalar comparison value
    private static bool isScalarComparisonArg(ColumnarArgument arg) {
        if (!exists arg.scalar) {
            arg.scalar = arg.arg instanceof hash<DataProviderExpression>
                ? isScalarExpressionArg(arg)
                : !(arg.arg instanceof hash<DataProviderFieldReference>);
        }
        return arg.scalar;
    }

    #! Returns True if an expression can be evaluated once without row data
    private static bool isScalarExpressionArg(ColumnarArgument expr) {
        string op = OperatorAliasMap{expr.arg.exp} ?? expr.arg.exp;
        list<ColumnarArgument> args = expr.getArgs();
        if (op == DP_EXPR_VALUE) {
            return args.size() == 1 && isScalarComparisonArg(args[0]);
        }
        if (isArithmeticOperator(op)) {
            return args.size() >= 2 && allArgsScalar(args);
        }
        if (isNumericFunction(op) || isDateDurationFunction(op) || isDatePartFunction(op)) {
            return args.size() >= 1 && allArgsScalar(args);
        }
        if (isTrimFunction(op) || op == DP_OP_TO_LOWER || op == DP_OP_TO_UPPER
                || op == DP_FUNC_CONCAT || op == DP_FUNC_COALESCE) {
            return args.size() >= 1 && allArgsScalar(args);
        }
        if (op == DP_FUNC_NULLIF) {
            return args.size() == 2 && allArgsScalar(args);
        }
        if (isComparisonOperator(op)) {
            return args.size() == 2 && allArgsScalar(args);
        }
        if (op == DP_OP_AND || op == DP_OP_OR) {
            return args.size() > 0 && allArgsScalar(args);
        }
        if (op == DP_SEARCH_OP_NOT) {
            return args.size() == 1 && isScalarComparisonArg(args[0]);
        }
        if (op == DP_SEARCH_OP_BETWEEN || op == DP_OP_RANGE) {
            return args.size() == 3 && allArgsScalar(args);
        }
        if (op == DP_SEARCH_OP_IN || op == DP_OP_NOT_IN) {
            return args.size() >= 2 && allArgsScalar(args);
        }
        if (op == DP_OP_TERNARY) {
            return args.size() == 3 && allArgsScalar(args);
        }
        if (op == DP_FUNC_INDEX) {
            return args.size() == 2 && allArgsScalar(args);
        }
        if (op == DP_FUNC_SLICE || op == DP_FUNC_KEY) {
            return args.size() >= 2 && allArgsScalar(args);
        }
        return False;
    }

    #! Returns True if the operator builds a relative date/time scalar
    private static bool isDateDurationFunction(string op) {
        switch (op) {
            case DP_FUNC_YEARS:
            case DP_FUNC_MONTHS:
            case DP_FUNC_WEEKS:
            case DP_FUNC_DAYS:
            case DP_FUNC_HOURS:
            case DP_FUNC_MINUTES:
            case DP_FUNC_SECONDS:
            case DP_FUNC_MILLISECONDS:
            case DP_FUNC_MICROSECONDS:
                return True;
        }
        return False;
    }

    #! Unwraps serialized literal expression arguments
    private static auto unwrapComparisonValue(auto arg) {
        if (arg.typeCode() == NT_HASH && arg.hasKey("value") && !arg.hasKey("field") && !arg.hasKey("exp")) {
            return arg.value;
        }
        if (arg instanceof hash<DataProviderExpression> && isScalarComparisonArg(new ColumnarArgument(arg))) {
            return evalScalarExpressionValue(cast<hash<DataProviderExpression>>(arg));
        }
        return arg;
    }

    #! Returns the value of an argument of a row-independent expression, which is row-independent as well
    private static auto getScalarArgumentValue(auto arg) {
        return arg instanceof hash<DataProviderExpression>
            ? evalScalarExpressionValue(cast<hash<DataProviderExpression>>(arg))
            : unwrapComparisonValue(arg);
    }

    #! Evaluates a row-independent expression once for vectorized comparisons
    private static auto evalScalarExpressionValue(hash<DataProviderExpression> expr) {
        string op = OperatorAliasMap{expr.exp} ?? expr.exp;
        if (op == DP_EXPR_VALUE) {
            return getScalarArgumentValue(expr.args[0]);
        }
        if (isArithmeticOperator(op)) {
            auto result = getScalarArgumentValue(expr.args[0]);
            for (int i = 1; i < expr.args.size(); ++i) {
                result = applyArithmetic(op, result, getScalarArgumentValue(expr.args[i]));
            }
            return result;
        }
        if (isNumericFunction(op)) {
            return applyNumericFunction(op, getScalarArgumentValue(expr.args[0]),
                expr.args.size() > 1 ? getScalarArgumentValue(expr.args[1]) : 0);
        }
        if (isTrimFunction(op)) {
            return applyTrimFunction(op, getScalarArgumentValue(expr.args[0]),
                expr.args.size() > 1 ? getScalarArgumentValue(expr.args[1]) : NOTHING);
        }
        if (isDateDurationFunction(op)) {
            return applyDateDurationFunction(op, getScalarArgumentValue(expr.args[0]));
        }
        if (isDatePartFunction(op)) {
            return applyDatePartFunction(op, getScalarArgumentValue(expr.args[0]));
        }
        switch (op) {
            case DP_OP_TO_LOWER: {
                softstring value = getScalarArgumentValue(expr.args[0]);
                return value.lwr();
            }
            case DP_OP_TO_UPPER: {
                softstring value = getScalarArgumentValue(expr.args[0]);
                return value.upr();
            }
            case DP_FUNC_COALESCE:
                foreach auto arg in (expr.args) {
                    auto value = getScalarArgumentValue(arg);
                    if (exists value && value !== NULL) {
                        return value;
                    }
                }
                return NOTHING;
            case DP_FUNC_NULLIF:
                return dp_nullif(getScalarArgumentValue(expr.args[0]), getScalarArgumentValue(expr.args[1]));
            case DP_FUNC_CONCAT:
                return concatValues((map getScalarArgumentValue($1), expr.args));
            case DP_OP_TERNARY:
                return valueTruthy(getScalarArgumentValue(expr.args[0]))
                    ? getScalarArgumentValue(expr.args[1]) : getScalarArgumentValue(expr.args[2]);
            case DP_FUNC_INDEX:
                return applyIndexAccessorValue(getScalarArgumentValue(expr.args[0]),
                    getScalarArgumentValue(expr.args[1]));
            case DP_FUNC_SLICE:
                return applySliceAccessorValue(getScalarArgumentValue(expr.args[0]),
                    (map getScalarArgumentValue($1), expr.args[1..]));
            case DP_FUNC_KEY: {
                list<string> key_list = ();
                foreach auto key in (expr.args[1..]) {
                    push key_list, getScalarArgumentValue(key);
                }
                return AbstractDataProvider::applyKeyAccessorImpl(getScalarArgumentValue(expr.args[0]), key_list);
            }
            case DP_OP_AND:
                return all valueTruthy(getScalarArgumentValue($1)), expr.args;
            case DP_OP_OR:
                return any valueTruthy(getScalarArgumentValue($1)), expr.args;
            case DP_SEARCH_OP_NOT:
                return !valueTruthy(getScalarArgumentValue(expr.args[0]));
            case DP_SEARCH_OP_BETWEEN: {
                auto value = getScalarArgumentValue(expr.args[0]);
                return compareScalar(value, DP_SEARCH_OP_GE, getScalarArgumentValue(expr.args[1]))
                    && compareScalar(value, DP_SEARCH_OP_LE, getScalarArgumentValue(expr.args[2]));
            }
            case DP_OP_RANGE: {
                auto value = getScalarArgumentValue(expr.args[0]);
                return compareScalar(value, DP_SEARCH_OP_GE, getScalarArgumentValue(expr.args[1]))
                    && compareScalar(value, DP_SEARCH_OP_LT, getScalarArgumentValue(expr.args[2]));
            }
            case DP_SEARCH_OP_IN:
            case DP_OP_NOT_IN:
                return evalInPredicate(getScalarArgumentValue(expr.args[0]),
                    (map getScalarArgumentValue($1), expr.args[1..]), op == DP_OP_NOT_IN);
        }
        if (isComparisonOperator(op)) {
            return compareScalar(getScalarArgumentValue(expr.args[0]), op, getScalarArgumentValue(expr.args[1]));
        }
        throw "EXPRESSION-FILTER-ERROR", sprintf("cannot evaluate scalar expression %y", expr.exp);
    }

    #! Inverts a comparison operator when the field reference is on the right side
    private static *string invertComparisonOperator(string op) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
                return DP_SEARCH_OP_EQ;
            case DP_SEARCH_OP_NE:
                return DP_SEARCH_OP_NE;
            case DP_OP_ABSOLUTE_EQ:
                return DP_OP_ABSOLUTE_EQ;
            case DP_OP_ABSOLUTE_NE:
                return DP_OP_ABSOLUTE_NE;
            case DP_SEARCH_OP_GT:
                return DP_SEARCH_OP_LT;
            case DP_SEARCH_OP_GE:
                return DP_SEARCH_OP_LE;
            case DP_SEARCH_OP_LT:
                return DP_SEARCH_OP_GT;
            case DP_SEARCH_OP_LE:
                return DP_SEARCH_OP_GE;
        }
        return;
    }

    #! Applies a vectorized comparison to a DataFrame block
    private static auto applyDataFrameComparison(auto df, hash<DataProviderExpression> expr, string field, string op,
            auto value) {
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
                # a number is compared with each value as DPQL compares a float with a number, by row
                if (value.typeCode() == NT_NUMBER) {
                    return filterDataFrameViaRows(df, expr);
                }
                return df.filter(field, op, value);
            case DP_OP_CONTAINS:
                return df.filter(field, "contains", value);
            case DP_OP_STARTS_WITH:
                return df.filter(field, "startswith", value);
            case DP_OP_ENDS_WITH:
                return df.filter(field, "endswith", value);
        }
        return filterDataFrameViaRows(df, expr);
    }

    #! Fallback path for expressions that are not vectorized yet
    private static auto filterDataFrameViaRows(auto df, hash<DataProviderExpression> expr) {
        list<auto> filtered();
        foreach hash<auto> rec in (df.toRecords()) {
            if (AbstractDataProvider::evalConditionPart(rec, expr)) {
                push filtered, rec;
            }
        }
        if (!filtered) {
            return df.head(0);
        }
        return AbstractDataProcessor::getDataFrameClass().newObject(filtered);
    }
}
}
