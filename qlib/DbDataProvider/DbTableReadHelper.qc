# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbTableReadHelper class definition

/* DbTableReadHelper.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DbDataProvider module
public namespace DbDataProvider {
#! The reads of a relation through a SqlUtil table object, shared by the table and the view data providers
/** A search condition that is an expression is split into the part that the database evaluates and a residual part
    that is evaluated on the rows returned, which requires the \c allow_client_side_filter search option.
*/
class DbTableReadHelper {
    public {
        #! Comparison operators with the same result for each integer if a number is rounded up to the next integer
        const RoundedUpOps = {
            DP_SEARCH_OP_LT: True,
            DP_SEARCH_OP_GE: True,
        };

        #! Comparison operators with the same result for each integer if a number is rounded down to an integer
        const RoundedDownOps = {
            DP_SEARCH_OP_LE: True,
            DP_SEARCH_OP_GT: True,
        };

        #! Comparison operators for the order of two values
        const OrderOps = RoundedUpOps + RoundedDownOps;

        #! The type codes of columns with numbers
        const NumericTypeCodes = {
            NT_INT: True,
            NT_FLOAT: True,
            NT_NUMBER: True,
        };

        #! The comparison operators for a column with numbers, with the operator that has the same result if the
        #! operands are exchanged
        const NumberCompareOps = OrderOps + {
            DP_SEARCH_OP_LT: DP_SEARCH_OP_GT,
            DP_SEARCH_OP_GE: DP_SEARCH_OP_LE,
            DP_SEARCH_OP_LE: DP_SEARCH_OP_GE,
            DP_SEARCH_OP_GT: DP_SEARCH_OP_LT,
            DP_SEARCH_OP_EQ: DP_SEARCH_OP_EQ,
            DP_SEARCH_OP_NE: DP_SEARCH_OP_NE,
            DP_SEARCH_OP_IN: DP_SEARCH_OP_IN,
            DP_OP_NOT_IN: DP_OP_NOT_IN,
            DP_SEARCH_OP_BETWEEN: DP_SEARCH_OP_BETWEEN,
        };
    }

    #! Rolls back a transaction that the current thread holds only since an operation that failed
    /** When a statement fails before the object that would release its implicit transaction exists, as when the
        constructor of an iterator fails, the transaction lock acquired by the statement must be released here.  An
        error in the rollback itself is ignored, so the caller rethrows the error of the operation.

        @param ds the datasource
        @param in_trans @ref True if the current thread held a transaction before the operation; nothing is done then
    */
    static releaseImplicitTransaction(AbstractDatasource ds, bool in_trans) {
        if (in_trans || !ds.currentThreadInTransaction()) {
            return;
        }
        try {
            ds.rollback();
        } catch (hash<ExceptionInfo> ex) {
            # the error of the failed operation is the error to report
        }
    }

    #! Returns the description of the columns of a statement, or @ref nothing if the driver cannot give it
    static *hash<auto> getDescription(AbstractSQLStatement stmt) {
        try {
            return stmt.describe();
        } catch (hash<ExceptionInfo> ex) {
            # only a later request for the record type needs it, which then gives the error
        }
    }

    #! Returns the record type of a search with the given search options
    /** @param table the table
        @param search_options the search options; a search with the \c "recursive" search option returns the rows of
        the common table expression of a recursive query

        @return the record type of the search

        @since DbDataProvider 2.5
    */
    static *hash<string, AbstractDataField> getSearchRecordType(AbstractTable table, *hash<auto> search_options) {
        if (exists search_options.recursive) {
            return table.getRecursiveQueryRecordType(search_options.recursive);
        }
        return table.getRecordType();
    }

    # SQLite returns storage values even for columns declared as dates and booleans. Only convert
    # table columns, never an expression that happens to have the same alias.
    static *hash<string, int> sqliteFields(AbstractTable table, *hash<auto> options) {
        if (table.getDatasource().getDriverName() != "sqlite3") {
            return;
        }
        hash<string, int> fields;
        # Read the columns directly. Building a record type here would register fields outside the
        # tenant build scope when a tenant reads a table lent by the host.
        foreach AbstractColumn column in (table.describe().iterator()) {
            if ((column.qore_type == Type::Date || column.qore_type == Type::Boolean)
                    && (!options.columns || inlist("*", options.columns) || inlist(column.name, options.columns))) {
                fields{column.name} = column.qore_type == Type::Date ? NT_DATE : NT_BOOLEAN;
            }
        }
        return fields ? fields : NOTHING;
    }

    static auto sqliteValue(int type, auto value) {
        if (!exists value || value.typeCode() == NT_NULL || value.typeCode() == type) {
            return value;
        }
        if (type == NT_BOOLEAN) {
            if (value.typeCode() == NT_INT) {
                return value != 0;
            }
            if (value.typeCode() == NT_STRING && value =~ /^(true|false|1|0)\z/i) {
                return value == "1" || value.lwr() == "true";
            }
        } else if (value.typeCode() == NT_STRING
                && value =~ /^\d{4}-\d\d-\d\d(?:[T ](?:[01]\d|2[0-3]):[0-5]\d(?::[0-5]\d(?:\.\d+)?)?(?:Z|[+-](?:[01]\d|2[0-3]):?[0-5]\d)?)?\z/) {
            # Reject a calendar date normalized to another day by the date parser.
            *date d;
            try {
                # SQLite interprets dates without a zone as UTC, regardless of the reader's time zone.
                if (value.size() == 10) {
                    d = date(value + "T00:00:00Z");
                } else {
                    d = date(value =~ /(?:Z|[+-]\d\d:?\d\d)\z/ ? value : value + "Z");
                }
            } catch (hash<ExceptionInfo> ex) {
                return value;
            }
            if (d.format("YYYY-MM-DD") == value.substr(0, 10)) {
                return d;
            }
        }
        # SQLite allows any storage class in these columns. A read must not lose the original value.
        return value;
    }

    # Generic arithmetic can turn a null date plus a duration into a duration. Check the operands
    # at the comparison, inside any surrounding OR or NOT. Functions such as coalesce handle null
    # themselves, so do not look through them.
    # Remove this guard when the missing-value comparison series lands (Refs #10184).
    static auto sqlitePredicate(auto arg, hash<string, int> fields) {
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return arg;
        }
        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        if (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT) {
            arg.args = map DbTableReadHelper::sqlitePredicate($1, fields), arg.args;
        } else if (NumberCompareOps{op}) {
            # NULL plus a nonzero duration can give that duration. Equality to null also succeeds
            # when any required operand is missing. Inequality still needs every operand.
            bool eq_null = op == DP_SEARCH_OP_EQ && (!exists arg.args[0] || !exists arg.args[1]
                || arg.args[0].typeCode() == NT_NULL || arg.args[1].typeCode() == NT_NULL);
            list<auto!> pending = arg.args;
            list<auto!> tests = ();
            while (pending) {
                auto value = pop pending;
                if (value instanceof hash<DataProviderFieldReference> && exists fields{value.field}) {
                    push tests, <DataProviderExpression>{"exp": eq_null ? DP_OP_IS_NULL : DP_OP_IS_NOT_NULL,
                        "args": (value,)};
                } else if (value instanceof hash<DataProviderExpression>
                        && (value.exp == DP_OP_PLUS || value.exp == DP_OP_MINUS)) {
                    pending += value.args;
                }
            }
            if (tests) {
                push tests, arg;
                return <DataProviderExpression>{"exp": eq_null ? DP_OP_OR : DP_OP_AND, "args": tests};
            }
        }
        return arg;
    }

    static *hash<string, list<auto>> sqliteColumns(hash<string, list<auto>> block, *hash<string, int> fields) {
        # An empty hash would be counted as one row with no fields by the shape detector.
        if (!block) {
            return;
        }
        foreach string field in (keys fields) {
            if (block{field}) {
                block{field} = map sqliteValue(fields{field}, $1), block{field};
            }
        }
        return block;
    }

    #! Returns a statement for a select on the given table, releasing any implicit transaction if it fails
    /** @param table the table
        @param select_options the select options, including any \c where clause
    */
    static AbstractSQLStatement getTableStatement(AbstractTable table, *hash<auto> select_options) {
        AbstractDatasource ds = table.getDatasource();
        bool in_trans = ds.currentThreadInTransaction();
        try {
            return table.getStatement(select_options);
        } catch (hash<ExceptionInfo> ex) {
            DbTableReadHelper::releaseImplicitTransaction(ds, in_trans);
            rethrow;
        }
    }

    #! Returns a condition with the numbers that are compared with columns in an exact form
    /** A number and a string are given to the database as text, which the database can read as a float, so that
        \c 5.9999999999999999n selects the rows with 6 in an integer column, and \c "9007199254740993.0" those with
        \c 9007199254740992.  Such a string is given as an integer instead.  A number with a fraction that a float
        cannot hold is refused, unless the comparison has the same result with the rounded number, such as
        <tt>id < 5.9999999999999999</tt>.  A number whose fraction a float can hold, such as \c 5.5n, stays as it is.

        A number that is not zero but is zero as a float, such as \c "1e-400", or infinite, such as \c "1e400", is
        refused in the same way for each column with numbers, and a number outside the range of an integer for an
        integer column.

        The record type is only read if the condition has a number that a float or an integer cannot hold.

        @param table the table
        @param where_cond the condition: an expression or a SqlUtil where clause
        @param search_options the search options

        @return the condition to use

        @throw FIELD-VALUE-ERROR a number that is compared with a column could be read as another number
    */
    static *hash<auto> getNumberCondition(AbstractTable table, *hash<auto> where_cond, *hash<auto> search_options) {
        return DbTableReadHelper::getNumberCondition(where_cond, int sub (string field) {
            *hash<string, AbstractDataField> rec = DbTableReadHelper::getSearchRecordType(table, search_options);
            return rec{field} ? rec{field}.getType().getBaseTypeCode() : NT_NOTHING;
        });
    }

    #! Returns a condition with the numbers that are compared with columns in an exact form
    /** @param where_cond the condition: an expression or a SqlUtil where clause
        @param get_type returns the base type code of the column with the given name
    */
    private static *hash<auto> getNumberCondition(*hash<auto> where_cond, code<int(string)> get_type) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            return DbTableReadHelper::getNumberExpression(cast<hash<DataProviderExpression>>(where_cond), get_type);
        }
        *hash<auto> rv = where_cond;
        foreach hash<auto> i in (where_cond.pairIterator()) {
            if (DbTableReadHelper::isOrOperator(i.value)) {
                rv{i.key}.arg = map $1.typeCode() == NT_HASH
                    ? DbTableReadHelper::getNumberCondition($1, get_type)
                    : $1, i.value.arg;
                continue;
            }
            # remove any disposable unique prefix, as SqlUtil does
            string field = i.key;
            field =~ s/^[0-9]+://;
            rv{i.key} = DbTableReadHelper::getNumberOperator(field, i.value, get_type);
        }
        return rv;
    }

    #! Returns an expression with the numbers that are compared with columns in an exact form
    private static hash<DataProviderExpression> getNumberExpression(hash<DataProviderExpression> exp,
            code<int(string)> get_type) {
        # the column is the first operand of a comparison, or the second one of a comparison of two operands
        int column = exp.args[0] instanceof hash<DataProviderFieldReference> ? 0 : 1;
        *string field;
        if (NumberCompareOps{exp.exp} && (!column || exp.args.size() == 2)
                && exp.args[column] instanceof hash<DataProviderFieldReference>) {
            field = DbTableDataProvider::getColumnReference(exp.args[column]).field;
        }
        list<auto!> operands = ();
        foreach auto operand in (exp.args) {
            # the fields of the items of a list are not columns
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                push operands, operand;
                continue;
            }
            if (operand instanceof hash<DataProviderExpression>) {
                operand = DbTableReadHelper::getNumberExpression(cast<hash<DataProviderExpression>>(operand),
                    get_type);
            } else if (field && $# != column) {
                string op = column ? NumberCompareOps{exp.exp} : exp.exp;
                if (op == DP_SEARCH_OP_BETWEEN && exp.args.size() == 3) {
                    op = $# == 1 ? DP_SEARCH_OP_GE : DP_SEARCH_OP_LE;
                }
                operand = DbTableReadHelper::getNumberValue(field, op, operand, get_type);
            }
            push operands, operand;
        }
        exp.args = operands;
        return exp;
    }

    #! Returns the value of a column in a SqlUtil where clause with its numbers in an exact form
    private static auto getNumberOperator(string field, auto value, code<int(string)> get_type) {
        if (value.typeCode() != NT_HASH) {
            return DbTableReadHelper::getNumberValue(field, DP_SEARCH_OP_EQ, value, get_type);
        }
        # a typed hash without the members, such as a column operator, cannot be read with the "." operator
        if (!value.hasKey("op")) {
            return value;
        }
        if (!value.hasKey("arg")) {
            if (value.op.typeCode() == NT_STRING && (AbstractDataProvider::isKnownOperator(value.op)
                    || SqlUtil::DefaultOpMap{value.op})) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, value.op);
            }
            return value;
        }
        if (DbTableReadHelper::isOrOperator(value)) {
            value.arg = map $1.typeCode() == NT_HASH
                ? DbTableReadHelper::getNumberCondition($1, get_type) : $1, value.arg;
            return value;
        }
        if (value.op == OP_NOT) {
            value.arg = DbTableReadHelper::getNumberOperator(field, value.arg, get_type);
        } else if (value.op == OP_IN_SELECT && value.arg.typeCode() == NT_HASH
                && value.arg.hasKey("select_hash") && value.arg.select_hash.typeCode() == NT_HASH
                && value.arg.select_hash.hasKey("where")) {
            # validate operators inside op_in_select() subqueries on search, update, and delete (qore#10161)
            DbTableReadHelper::checkSqlUtilSubqueryOperators(value.arg.select_hash.where);
        } else if (NumberCompareOps{value.op}) {
            value.arg = DbTableReadHelper::getNumberValue(field, value.op, value.arg, get_type);
        }
        return value;
    }

    #! Returns a value that is compared with a column in an exact form if the column has numbers
    /** @param field the name of the column
        @param op the comparison operator, with the column as the first operand
        @param value the value or a list of values
        @param get_type returns the base type code of the column with the given name

        @throw FIELD-VALUE-ERROR the value has a fraction that a float cannot hold or is outside the range of the
        column, and the comparison with the rounded number would have another result
    */
    private static auto getNumberValue(string field, string op, auto value, code<int(string)> get_type) {
        switch (value.typeCode()) {
            case NT_LIST: {
                bool range = op == DP_SEARCH_OP_BETWEEN && value.size() == 2;
                list<auto!> rv = ();
                foreach auto elem in (value) {
                    push rv, DbTableReadHelper::getNumberValue(field,
                        range ? ($# ? DP_SEARCH_OP_LE : DP_SEARCH_OP_GE) : op, elem, get_type);
                }
                return rv;
            }
            case NT_STRING:
                # the text of an integer in the range is exact
                if (value.size() < 19 && value =~ /^[-+]?[0-9]+$/ || !DataProvider::isNumberText(value)) {
                    return value;
                }
                break;
            case NT_NUMBER:
                break;
            default:
                return value;
        }
        # the text of a number is without the rounding error of a calculation
        number n = number(value.typeCode() == NT_STRING ? trim(value) : DataProvider::getExactNumberText(value));
        float f = n.toFloat();
        # NaN and an infinite value minus itself are not zero
        bool finite = n - n == 0n;
        # the database can read the number as a rounded one, which some operators compare with the same result
        bool rounded_right = finite && (f > n ? RoundedUpOps{op} : RoundedDownOps{op}) ?? False;
        if (!finite || DataProvider::isOutsideFloatRange(value)) {
            # a string that no number can hold has no order here
            rounded_right = rounded_right && n != 0n;
            if (rounded_right || !NumericTypeCodes{get_type(field)}) {
                return value;
            }
            throw "FIELD-VALUE-ERROR", sprintf("field %y: the number compared with operator %y is outside the range of "
                "a float; the database could compare it as zero or as infinity", field, op);
        }
        if (!(n > -9223372036854775809n && n < 9223372036854775808n)) {
            # the order is the same if the float is outside the range of an integer too
            if (rounded_right || (OrderOps{op} && f.abs() > 9223372036854775808.0) || get_type(field) != NT_INT) {
                return value;
            }
            throw "FIELD-VALUE-ERROR", sprintf("field %y: the number compared with operator %y is outside the range of "
                "an integer; the database could compare it as the nearest integer", field, op);
        }
        # a float holds every integer up to 2^53
        bool exact = abs(n) < 9007199254740992n;
        int whole = n.toInt();
        if (whole == n) {
            # the text of a whole number is that of an integer
            return exact || value.typeCode() == NT_NUMBER || get_type(field) != NT_INT ? value : whole;
        }
        if (f != f.toInt()) {
            return value;
        }
        # from 2^53 on there can be other integers between the number and the float
        if ((exact && rounded_right) || get_type(field) != NT_INT) {
            return value;
        }
        throw "FIELD-VALUE-ERROR", sprintf("field %y: the number compared with operator %y has a fraction with more "
            "digits than a float has; the database could compare it as another integer", field, op);
    }

    #! Returns @ref True if the where hash is a SqlUtil where clause
    /** A where hash is a SqlUtil where clause if a value is a SqlUtil operator hash, as returned by the
        @ref sql_op_funcs "SqlUtil operator functions" such as @ref SqlUtil::op_gt() "op_gt()" and by
        @ref SqlUtil::wop_or() "wop_or()", or a SqlUtil column operator hash
    */
    static bool isSqlUtilWhere(*hash<auto> where_cond) {
        if (!where_cond || where_cond instanceof hash<DataProviderExpression>) {
            return False;
        }
        foreach auto value in (where_cond.iterator()) {
            if (value instanceof hash<OperatorInfo> || value instanceof hash<ColumnOperatorInfo>) {
                return True;
            }
        }
        return False;
    }

    #! Returns a SqlUtil where clause with its plain values converted to the types of their fields
    /** The where clause is evaluated by SqlUtil, with SqlUtil's semantics for its operators.  A key may have a
        disposable unique prefix (<tt>"1:id"</tt>) to give more than one condition on a column, as in SqlUtil, and the
        conditions of a @ref SqlUtil::wop_or() "wop_or()" operator are where clauses themselves.

        @param provider_name the name of the provider for error messages
        @param rec the record type of the relation
        @param where_cond the SqlUtil where clause

        @return the where clause with each plain value converted to the type of its field

        @throw INVALID-FIELD a key names no field of the relation
    */
    static hash<auto> processSqlUtilWhere(string provider_name, hash<string, AbstractDataField> rec,
            hash<auto> where_cond) {
        hash<auto> rv;
        foreach hash<auto> i in (where_cond.pairIterator()) {
            if (DbTableReadHelper::isOrOperator(i.value)) {
                # each element of the argument of an "or" operator is a where clause; note that wop_or(hash, hash)
                # strips hash<OperatorInfo> from nested OR values, leaving a plain hash with op == OP_OR
                auto op = i.value;
                op.arg = map DbTableReadHelper::processSqlUtilWhere(provider_name, rec, $1), i.value.arg;
                rv{i.key} = op;
                continue;
            }
            # remove any disposable unique prefix, as SqlUtil does
            string field = i.key;
            field =~ s/^[0-9]+://;
            if (!rec{field}) {
                throw "INVALID-FIELD", sprintf("data provider %y: field %y is not a defined field; valid fields: %y",
                    provider_name, field, keys rec);
            }
            # a hash is an operator; SqlUtil processes its arguments
            rv{i.key} = i.value.typeCode() == NT_HASH
                ? i.value
                : AbstractDataProvider::getConditionValue(rec{field}, i.value, rec{field}.acceptsValue(i.value));
        }
        return rv;
    }

    #! Returns @ref True if the value of a SqlUtil where clause is an "or" operator with a list of where clauses
    private static bool isOrOperator(auto value) {
        # a typed hash without the members, such as a column operator, cannot be read with the "." operator
        return value.typeCode() == NT_HASH && value.hasKey("op") && value.op == OP_OR
            && value.hasKey("arg") && value.arg.typeCode() == NT_LIST;
    }

    #! Rejects empty or blank string values for non-text fields in the SqlUtil where clause of an update or delete
    /** The where clause is walked as SqlUtil walks it when it makes the SQL: the conditions of
        @ref SqlUtil::wop_or() "wop_or()" operators are checked at any level, also in an
        @ref SqlUtil::op_not() "op_not()" or @ref SqlUtil::op_trunc_date() "op_trunc_date()" operator, each with its own
        field, and so are the values of comparison operators (see
        AbstractDataProvider::checkMutationConditionValue()).  Keys that name no field, and the arguments of other
        operators, are not checked here

        @param rec the record type of the relation
        @param where_cond the SqlUtil where clause
        @param table the table of the relation; if given, the where clauses of the subqueries of
        @ref SqlUtil::op_in_select() "op_in_select()" operators are checked with the columns of their own tables

        @throw FIELD-VALUE-ERROR an empty or blank string is given for a field that does not take text
    */
    static checkSqlUtilMutationWhere(*hash<string, AbstractDataField> rec, hash<auto> where_cond,
            *AbstractTable table) {
        foreach hash<auto> i in (where_cond.pairIterator()) {
            # remove any disposable unique prefix, as SqlUtil does
            string name = i.key;
            name =~ s/^[0-9]+://;
            DbTableReadHelper::checkSqlUtilMutationValue(rec, name, i.value, table);
        }
    }

    #! Checks a value of a SqlUtil where clause
    private static checkSqlUtilMutationValue(*hash<string, AbstractDataField> rec, string name, auto value,
            *AbstractTable table) {
        if (DbTableReadHelper::isOrOperator(value)) {
            # the conditions name their own fields; the field that the operator is given for is not compared
            map DbTableReadHelper::checkSqlUtilMutationWhere(rec, $1, table), value.arg, $1.typeCode() == NT_HASH;
            return;
        }
        if (value.typeCode() == NT_HASH && value.hasKey("cop")) {
            # cop_value() is compared as its argument; the results of other column operators are not checked
            if (value.cop != COP_VALUE) {
                return;
            }
            value = value.arg;
        }
        if (value.typeCode() == NT_HASH && value.hasKey("op")) {
            if (!value.hasKey("arg")) {
                if (value.op.typeCode() == NT_STRING && (AbstractDataProvider::isKnownOperator(value.op)
                        || SqlUtil::DefaultOpMap{value.op})) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", name, value.op);
                }
            } else {
                switch (value.op) {
                    case OP_NOT:
                        if (value.arg.typeCode() == NT_HASH && value.arg.hasKey("op") && !value.arg.hasKey("arg")
                                && value.arg.op.typeCode() == NT_STRING) {
                            throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", name, value.arg.op);
                        }
                        DbTableReadHelper::checkSqlUtilMutationValue(rec, name, value.arg, table);
                        return;

                    case OP_TRUNC_DATE:
                        if (value.arg.typeCode() == NT_HASH && value.arg.hasKey("arg")) {
                            DbTableReadHelper::checkSqlUtilMutationValue(rec, name, value.arg."arg", table);
                        }
                        return;

                    case OP_IN_SELECT:
                        if (table) {
                            DbTableReadHelper::checkSqlUtilSubquery(table, value.arg);
                        }
                        return;
                }
            }
        }
        if (*AbstractDataField field = rec{name}) {
            AbstractDataProvider::checkMutationConditionValue(name, field, value);
        }
    }

    #! Checks the where clause of a subquery with the columns of the subquery's table
    private static checkSqlUtilSubquery(AbstractTable table, auto arg) {
        # anything else is an error when the SQL is made
        if (arg.typeCode() != NT_HASH || !arg.hasKey("table") || !arg.hasKey("select_hash")
            || arg.select_hash.typeCode() != NT_HASH || !arg.select_hash.hasKey("where")) {
            return;
        }
        auto where_cond = arg.select_hash.where;
        # validate operator hashes in the subquery even when there is no blank text (qore#10161)
        DbTableReadHelper::checkSqlUtilSubqueryOperators(where_cond);
        # the table is only looked up if it is needed
        if (!DbTableReadHelper::hasBlankText(where_cond)) {
            return;
        }
        AbstractTable subtable;
        if (arg.table.typeCode() == NT_STRING) {
            subtable = table.getSubtableFromString(arg.table);
        } else {
            subtable = table.getSubtableFromObject(arg.table instanceof Table
                ? cast<Table>(arg.table).getTable()
                : arg.table);
        }
        *hash<string, AbstractDataField> rec = subtable.getRecordType();
        if (where_cond instanceof hash<DataProviderExpression>) {
            DbTableReadHelper::checkMutationExpression(rec, where_cond, subtable);
            return;
        }
        # a list has the alternatives of an "or"
        softlist<auto> conds = where_cond;
        map DbTableReadHelper::checkSqlUtilMutationWhere(rec, $1, subtable), conds, $1.typeCode() == NT_HASH;
    }

    #! Validates operator hashes inside a SqlUtil subquery where clause without looking up the subtable
    private static checkSqlUtilSubqueryOperators(auto where_cond) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            return;
        }
        softlist<auto> conds = where_cond;
        foreach auto cond in (conds) {
            if (cond.typeCode() != NT_HASH) {
                continue;
            }
            foreach hash<auto> i in (cond.pairIterator()) {
                if (DbTableReadHelper::isOrOperator(i.value)) {
                    DbTableReadHelper::checkSqlUtilSubqueryOperators(i.value.arg);
                    continue;
                }
                DbTableReadHelper::checkSqlUtilSubqueryValue(i.key, i.value);
            }
        }
    }

    #! Validates a single value in a SqlUtil subquery where clause for operators without "arg"
    private static checkSqlUtilSubqueryValue(string field, auto value) {
        if (value.typeCode() != NT_HASH || !value.hasKey("op")) {
            return;
        }
        if (!value.hasKey("arg")) {
            if (value.op.typeCode() == NT_STRING && (AbstractDataProvider::isKnownOperator(value.op)
                    || SqlUtil::DefaultOpMap{value.op})) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, value.op);
            }
            return;
        }
        if (DbTableReadHelper::isOrOperator(value)) {
            DbTableReadHelper::checkSqlUtilSubqueryOperators(value.arg);
            return;
        }
        if (value.op == OP_NOT) {
            if (value.arg.typeCode() == NT_HASH && value.arg.hasKey("op") && !value.arg.hasKey("arg")
                    && value.arg.op.typeCode() == NT_STRING) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, value.arg.op);
            }
            DbTableReadHelper::checkSqlUtilSubqueryValue(field, value.arg);
        } else if (value.op == OP_IN_SELECT && value.arg.typeCode() == NT_HASH
                && value.arg.hasKey("select_hash") && value.arg.select_hash.typeCode() == NT_HASH
                && value.arg.select_hash.hasKey("where")) {
            DbTableReadHelper::checkSqlUtilSubqueryOperators(value.arg.select_hash.where);
        }
    }

    #! Checks the expression of an update or delete and the where clauses of its "in_select" operators
    /** @param rec the record type of the relation
        @param exp the condition
        @param table the table of the relation

        @throw FIELD-VALUE-ERROR a field that does not take text is compared with an empty or blank string
    */
    static checkMutationExpression(hash<string, AbstractDataField> rec, hash<DataProviderExpression> exp,
            AbstractTable table) {
        AbstractDataProvider::checkMutationExpressionValues(rec, exp, sub (hash<DataProviderExpression> nested) {
            if (nested.exp == OP_IN_SELECT) {
                DbTableReadHelper::checkSqlUtilSubquery(table, {
                    "table": nested.args[1],
                    "select_hash": nested.args[2],
                });
            }
        });
    }

    #! Returns @ref True if the value is or contains an empty or blank text
    private static bool hasBlankText(auto value) {
        switch (value.typeCode()) {
            case NT_STRING:
                return !trim(value).val();
            case NT_LIST:
            case NT_HASH:
                foreach auto i in (value.typeCode() == NT_LIST ? value : value.values()) {
                    if (DbTableReadHelper::hasBlankText(i)) {
                        return True;
                    }
                }
        }
        return False;
    }

    #! Returns an iterator for zero or more records of the relation matching the search options
    static AbstractDataProviderRecordIterator<hash<auto>> getReadIterator(AbstractTable table,
            *hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> split = DbTableReadHelper::getReadExpressionSplit(table, where_cond, search_options);
        try {
            return DbTableReadHelper::getReadIteratorFromSplit(table, split, search_options);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SUBSTR-BIND-LIMIT" || !search_options.allow_client_side_filter || !split.pushdown) {
                rethrow;
            }
        }
        return DbTableReadHelper::getSubstringFallback(table, where_cond, search_options);
    }

    #! Returns a bulk record interface for zero or more records of the relation matching the search options
    static AbstractDataProviderBulkRecordInterface getBulkReadInterface(AbstractTable table, int block_size,
            *hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> split = DbTableReadHelper::getReadExpressionSplit(table, where_cond, search_options);
        try {
            if (!exists split.client) {
                return new DbTableBulkRecordInterface(block_size, table, split.pushdown,
                    search_options - "allow_client_side_filter");
            }
            return DbTableReadHelper::getReadIteratorFromSplit(table, split, search_options).getBulkApi(block_size);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SUBSTR-BIND-LIMIT" || !search_options.allow_client_side_filter || !split.pushdown) {
                rethrow;
            }
        }
        return DbTableReadHelper::getSubstringFallback(table, where_cond, search_options).getBulkApi(block_size);
    }

    private static AbstractDataProviderRecordIterator<hash<auto>> getSubstringFallback(AbstractTable table,
            hash<auto> where_cond, *hash<auto> search_options) {
        # If another operator is SQL-only, preserve the reason the database cannot run this query.
        try {
            return DbTableReadHelper::getReadIteratorFromSplit(table, {"client": where_cond}, search_options);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DATA-PROVIDER-EXPRESSION-ERROR") {
                throw "SUBSTR-BIND-LIMIT", "SQL for substr() exceeds the limit of 1000 bind arguments and "
                    "the condition cannot be evaluated on the client", ex;
            }
            rethrow;
        }
    }

    #! Returns a single record of the relation matching the search options
    /** @throw MULTIPLE-RECORDS-ERROR multiple records found
    */
    static *hash<auto> searchSingleRecord(AbstractTable table, *hash<auto> where_cond, *hash<auto> search_options) {
        AbstractDataProviderRecordIterator<hash<auto>> i = DbTableReadHelper::getReadIterator(table, where_cond,
            search_options);
        *hash<auto> rv;
        if (i.next()) {
            rv = i.getValue();
        }
        if (i.next()) {
            throw "MULTIPLE-RECORDS-ERROR", sprintf("multiple records found for search: %y", where_cond);
        }
        return rv;
    }

    #! A residual predicate must never substitute the client clock for the database clock
    private static nothing checkClientClock(hash<DataProviderExpression> cond) {
        if (cond.exp == DP_FUNC_STATEMENT_TIME) {
            throw "SQLUTIL-EXPRESSION-NOT-PUSHDOWNABLE", "statement_time() requires database evaluation";
        }
        foreach auto arg in (cond.args) {
            if (arg instanceof hash<DataProviderExpression>) {
                checkClientClock(cast<hash<DataProviderExpression>>(arg));
            }
        }
    }

    #! Splits a read predicate into native SQL and optional client-side portions
    /** @throw CLIENT-SIDE-FILTER-DISABLED the predicate has a part that the database cannot evaluate and the
        \c allow_client_side_filter search option is not set
    */
    static hash<auto> getReadExpressionSplit(AbstractTable table, *hash<auto> where_cond,
            *hash<auto> search_options) {
        where_cond = DbTableReadHelper::getNumberCondition(table, where_cond, search_options);
        if (!(where_cond instanceof hash<DataProviderExpression>)) {
            return {"pushdown": where_cond, "client": NOTHING};
        }
        # a field that SqlUtil cannot name as a column is read client-side
        hash<auto> split = AbstractDataProvider::splitPushdownableExpression(
            cast<hash<DataProviderExpression>>(where_cond), table.getExpressionMap(),
            \DbTableDataProvider::getColumnReference());
        if (exists split.client) {
            checkClientClock(split.client);
        }
        if (exists split.client && !search_options.allow_client_side_filter) {
            throw "CLIENT-SIDE-FILTER-DISABLED", sprintf(
                "operator(s) in the search predicate have no native SQL implementation for database driver %y; "
                "set search option allow_client_side_filter to True to evaluate the residual predicate on returned "
                "rows, or rewrite the predicate using native operators", table.getDatasource().getDriverName());
        }
        return split;
    }

    #! Returns a read iterator from an already split expression
    /** @throw CLIENT-SIDE-FILTER-OPTIONS-UNSUPPORTED a search option cannot be combined with a client-side filter
    */
    static AbstractDataProviderRecordIterator<hash<auto>> getReadIteratorFromSplit(AbstractTable table,
            hash<auto> split, *hash<auto> search_options) {
        hash<auto> public_options = search_options - "allow_client_side_filter";
        if (!exists split.client) {
            return new DbTableRecordIterator(table, split.pushdown, public_options);
        }

        if (exists public_options.groupby || exists public_options.having) {
            throw "CLIENT-SIDE-FILTER-OPTIONS-UNSUPPORTED",
                "groupby and having search options cannot be combined with a client-side residual filter";
        }
        if (exists public_options.columns) {
            foreach auto column in (public_options.columns) {
                if (column.typeCode() != NT_STRING) {
                    throw "CLIENT-SIDE-FILTER-OPTIONS-UNSUPPORTED",
                        "computed column expressions cannot be combined with a client-side residual filter";
                }
            }
        }

        # Paging, projections, and result-count constraints must apply after the residual predicate. Query all
        # columns so the client expression has every field it may reference.
        hash<auto> native_options = public_options - ("columns", "limit", "offset", "requires_result", "max_records");
        # For SQLite the table iterator evaluates the predicate on a copy before paging or projection.
        bool sqlite = table.getDatasource().getDriverName() == "sqlite3";
        DbTableRecordIterator native_iter(table, split.pushdown, native_options, sqlite ? split.client : NOTHING);
        if (public_options.columns == ("*",)) {
            remove public_options.columns;
        }
        return new DbFilteredRecordIterator(native_iter, sqlite ? NOTHING : split.client, public_options,
            DbTableReadHelper::getSearchRecordType(table, public_options));
    }

    private {
        # Only the built-in definitions are constant. Driver and registered expressions can change between calls.
        const ClientExpressions = cast<hash<string, hash<DataProviderExpressionInfo>>>(
            map {
                $1.key: cast<hash<DataProviderExpressionInfo>>($1.value + {"supports_pushdown": False})
            }, DataProviderGenericExpressions.pairIterator()
        );
        const ClientAliases = select keys ClientExpressions, exists OperatorAliasMap{$1};
    }

    #! Returns expression info annotated with native pushdown capability
    static hash<string, hash<DataProviderExpressionInfo>> getTableExpressionInfo(AbstractTable table) {
        hash<string, hash<DataProviderExpressionInfo>> rv = cast<hash<string, hash<DataProviderExpressionInfo>>>(
            map {
                $1.key: cast<hash<DataProviderExpressionInfo>>(
                    $1.value.exp + {"supports_pushdown": exists $1.value.code})
            }, table.getExpressionMap().pairIterator()
        );
        # Keep driver definitions, including aliases that already resolve to a driver operation.
        auto client = ClientExpressions - keys rv;
        foreach string op in (ClientAliases) {
            if (rv{OperatorAliasMap{op}}) {
                delete client{op};
            }
        }
        foreach auto i in (AbstractDataProvider::getExtraExpressionInfo().pairIterator()) {
            if (!rv.hasKey(i.key) && !rv{OperatorAliasMap{i.key}}) {
                client{i.key} = cast<hash<DataProviderExpressionInfo>>(i.value + {"supports_pushdown": False});
            }
        }
        rv += client;
        return rv;
    }
}
}
