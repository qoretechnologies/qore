# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SalesforceRestRecordIterator class definition

/** SalesforceRestRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SalesforceRestDataProvider module
public namespace SalesforceRestDataProvider {
#! Defines the record iterator class for Table-based iterators
public class SalesforceRestRecordIterator inherits AbstractDataProviderRecordIterator<hash<auto>> {
    public {
    }

    private:internal {
        #! The REST client object for API calls (async, rooted at the versioned API base)
        RestClientIo::RestClientIo rest;

        #! current object name
        string name;

        #! The record info for this object
        hash<SalesforceRestRecordInfo> record_info;

        #! record iterator
        ListHashIterator i;

        #! if True, the records are changed, so an empty text is refused as a value in a condition
        bool for_change;

        #! the ID of the next page of the result, if any
        *string next_page;

        #! the pages that were read, except the first one
        hash<string, bool> pages;

        #! if True, there are no more records in a result with more than one page
        bool ended = False;
    }

    #! creates the iterator
    /** @param rest the REST client connection to the server
        @param name the name of the object
        @param record_info info about the current object
        @param where_cond the search conditions
        @param search_options search options; assumed to have already been processed for validity before this call
        @param for_change if @ref True, the records are updated or deleted, so an empty or blank text as a value
        in the condition is refused: it can stand for a value that was lost, and other records would be changed
    */
    constructor(RestClientIo::RestClientIo rest, string name, hash<SalesforceRestRecordInfo> record_info,
            *hash<auto> where_cond, *hash<auto> search_options, *bool for_change)
            : AbstractDataProviderRecordIterator(search_options.requires_result, search_options.max_records) {
        self.rest = rest;
        self.name = name;
        self.record_info = record_info;
        self.for_change = for_change ?? False;

        # make query
        string soql = makeQuery(where_cond, search_options);
        # SOQL contains spaces, quotes and commas, none of which are legal in a URI query value;
        # they must be percent-encoded or Salesforce answers "400 Bad Request"
        try {
            setPage(rest.restGet("query?q=" + encode_url(soql, True)).body);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, {
                "soql": soql,
            } + get_exception_arg_hash(ex.arg){"status_code", "body"};
        }
    }

    #! Returns @ref True if the iterator is valid
    /**
        @return @ref True if the iterator is valid
    */
    bool valid() {
        return i.valid();
    }

    #! Returns a single record if the iterator is valid
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element
    */
    hash<auto> getValue() {
        hash<auto> rv =  i.getValue() - "attributes";
        # convert JSON strings to native Qore date/time values
        map rv{$1} = date(rv{$1}), keys record_info.date_time_fields;
        map rv{$1} = date(rv{$1}), keys record_info.date_fields;
        return rv;
    }

    #! Returns the value of the given field in the current row, if the iterator is valid
    /** @param key the name of the field

        @return the value of the given field in the current row, if the iterator is valid

        @throw FIELD-ERROR invalid or unknown field name
    */
    auto memberGate(string key) {
        hash<auto> row = getValue();
        auto rv = row{key};
        if (!exists rv && !row.hasKey(key)) {
            throw "FIELD-ERROR", sprintf("the current record does not have field %y; valid fields: %y", key,
                keys row);
        }
        return rv;
    }

    #! Returns "or" clauses
    /** @param arglist the conditions to combine with "or"

        @return the conditions combined with "or" in parentheses

        @throw WHERE-ERROR there is no condition, or one of them is empty or is not a hash; an empty condition would
        match every record
    */
    string getOrClause(list<auto> arglist) {
        if (!arglist) {
            throw "WHERE-ERROR", "\"or\" has no conditions";
        }
        list<string> l = ();
        foreach auto cond in (arglist) {
            if (cond.typeCode() != NT_HASH || !cond) {
                throw "WHERE-ERROR", sprintf("condition %d of %d of \"or\" is empty or is not a hash (type %y)",
                    $# + 1, arglist.size(), cond.type());
            }
            string str = doWhereExpression(cond);
            # SOQL needs parentheses around conditions that are combined with "and" in one with "or"
            push l, cond.size() > 1 && !cond.exp ? "(" + str + ")" : str;
        }
        return "(" + (foldl $1 + " or " + $2, l) + ")";
    }

    #! Returns the SQL for a request
    string makeQuery(*hash<auto> where_cond, *hash<auto> search_options) {
        if (!soql_is_object_name(name)) {
            throw "SELECT-ERROR", sprintf("%y is not the name of an object", name);
        }
        string soql = sprintf("select %s from %s", getColumnNames(search_options.columns), name);
        if (search_options.scope) {
            string scope = search_options.scope;
            if (!SoqlScopes{scope.lwr()}) {
                throw "SELECT-ERROR", sprintf("unknown scope %y; known scopes: %y", scope, keys SoqlScopes);
            }
            soql += " using scope " + scope;
        }
        if (where_cond) {
            soql += " where " + doWhereExpression(where_cond);
        }
        if (search_options.groupby) {
            soql += " group by " + getColumnNames(search_options.groupby);
        }
        if (search_options.having) {
            soql += " having " + doWhereExpression(search_options.having);
        }
        if (search_options.orderby) {
            soql += " order by " + getOrderBy(search_options.orderby);
            if (search_options.orderby_desc) {
                soql += " desc";
            }
        }
        if (exists search_options.limit) {
            soql += " limit " + getCount("limit", search_options.limit);
        }
        if (exists search_options.offset) {
            if (!exists search_options.limit) {
                throw "SELECT-ERROR", sprintf("select 'offset' supplied (%y) without limit", search_options.offset);
            }
            soql += " offset " + getCount("offset", search_options.offset);
        }
        if (search_options.forview) {
            soql += " for view";
        }
        if (search_options.forreference) {
            soql += " for reference";
        }

        return soql;
    }

    #! Returns the record description, if available
    /** @return the record type of the iterator
    */
    *hash<string, AbstractDataField> getRecordType() {
        return record_info.record_type;
    }

    #! Returns the value as it is written in the query
    /** @param key the name of the field
        @param value the value

        @return the value as it is written in the query

        @throw WHERE-ERROR the value does not have the type of the field, such as a list, a hash, a number that is not
        finite, or a template reference, which is not resolved here; a query with another value would find other records
    */
    string getArgValue(string key, auto value) {
        *string type = getFieldType(key);
        switch (type) {
            case "datetime":
            case "date":
            case "time":
                return doDateTimeValue(key, type, value);

            case "int":
                if (value.typeCode() == NT_STRING) {
                    if (value =~ /^[+-]?[0-9]+\z/) {
                        return value;
                    }
                } else {
                    *string text = DataProvider::getIntegerText(value);
                    # the text "0" is false in a condition
                    if (exists text) {
                        return text;
                    }
                }
                break;

            case "percent":
            case "currency":
            case "double":
                # the digits are written without an exponent, which the syntax of SOQL does not describe
                *string text = DataProvider::getNumberText(value);
                # the text "0" is false in a condition
                if (exists text) {
                    return text;
                }
                break;

            case "boolean":
                if (value === True || value === 1 || value === "true") {
                    return "true";
                }
                if (value === False || value === 0 || value === "false") {
                    return "false";
                }
                break;

            default:
                if (value.typeCode() == NT_STRING) {
                    return getQuotedText(key, value, soql_escape_string(value));
                }
                break;
        }

        throw "WHERE-ERROR", sprintf("field %y of type %y cannot be compared with this value of type %y", key,
            type, value.type());
    }

    #! Returns the Salesforce type of a field or of the result of a function on one
    /** @return the type, or @ref nothing for a field of a related object, whose type is not known here
    */
    private *string getFieldType(string key) {
        if (*string type = record_info.field_types{key}) {
            return type;
        }
        *list<*string> l = (key =~ x/\A([A-Za-z_]+)\((.*)\)\z/);
        if (!l) {
            return;
        }
        auto type = SoqlFunctions{l[0].lwr()};
        return type === True ? getFieldType(l[1]) : type;
    }

    #! Returns the text of a pattern of the \c "like" operator
    /** @param key the name of the field
        @param value the pattern

        @return the text of the pattern

        @throw WHERE-ERROR the pattern is not a string

        @since %SalesforceRestDataProvider 2.8
    */
    string getLikeValue(string key, auto value) {
        if (value.typeCode() != NT_STRING) {
            throw "WHERE-ERROR", sprintf("the pattern for field %y must be a string; got type %y", key, value.type());
        }
        return getQuotedText(key, value, soql_escape_like(value));
    }

    #! Returns an escaped text in quotes
    /** @param key the name of the field
        @param value the value as it was given
        @param text the escaped text of the value

        @throw WHERE-ERROR the value is empty or blank and the condition is for an update or a delete: the value can
        stand for one that was lost, and the records without a value would be changed
    */
    private string getQuotedText(string key, string value, string text) {
        if (for_change && trim(value) == "") {
            throw "WHERE-ERROR", sprintf("a condition for changing records requires a value for field %y; got an empty "
                "or blank text", key);
        }
        return "'" + text + "'";
    }

    #! Returns the text of the values in a list operator
    /** @param key the name of the field
        @param values the values

        @return the text of the values, separated by commas

        @throw WHERE-ERROR there are no values, or a value does not have the type of the field

        @since %SalesforceRestDataProvider 2.9
    */
    string getListValue(string key, *softlist<auto> values) {
        if (!values) {
            throw "WHERE-ERROR", sprintf("the list of values for field %y is empty", key);
        }
        return foldl $1 + "," + $2, (map getArgValue(key, $1), values);
    }

    #! Returns the operator of a comparison with a date literal
    /** @since %SalesforceRestDataProvider 2.9
    */
    string getDateLiteralOperator(auto arg) {
        auto op = arg.typeCode() == NT_HASH ? arg.op : NOTHING;
        if (op.typeCode() != NT_STRING || op !~ /\A(?:=|!=|<>|<|<=|>|>=)\z/) {
            throw "WHERE-ERROR", sprintf("unknown operator %y in a comparison with a date literal", op);
        }
        return op;
    }

    #! Returns the date literal of a comparison
    /** @since %SalesforceRestDataProvider 2.9
    */
    string getDateLiteral(auto arg) {
        auto literal = arg.typeCode() == NT_HASH ? arg.literal : NOTHING;
        if (literal.typeCode() == NT_STRING) {
            string name = literal.upr();
            if (SoqlDateLiterals{name} || name =~ /\A(?:(?:LAST|NEXT)_N_(?:DAYS|WEEKS|MONTHS|QUARTERS|YEARS|FISCAL_QUARTERS|FISCAL_YEARS)|N_(?:DAYS|WEEKS|MONTHS|QUARTERS|YEARS|FISCAL_QUARTERS|FISCAL_YEARS)_AGO):[0-9]+\z/) {
                return name;
            }
        }
        throw "WHERE-ERROR", sprintf("unknown date literal %y", literal);
    }

    private string getCount(string option, auto value) {
        if (value.typeCode() != NT_INT || value < 0) {
            throw "SELECT-ERROR", sprintf("the value of option %y must be an integer that is not negative; got %y",
                option, value);
        }
        return value.toString();
    }

    private string getOrderBy(softlist<string> coll) {
        return foldl $1 + "," + $2, (map $1, coll, checkColumnName($1));
    }

    private bool checkColumnName(string col) {
        if (!record_info.record_type{col}) {
            throw "COLUMN-ERROR", sprintf("column %y is unknown; known columns: %y", col,
                keys record_info.record_type);
        }
        return True;
    }

    private string getColumnNames(*softlist<auto> column_names) {
        if (column_names) {
            list<string> exp_list;
            foreach auto col in (column_names) {
                switch (col.typeCode()) {
                    case NT_STRING:
                        if (!soql_is_field_expression(col, True)) {
                            throw "COLUMN-ERROR", sprintf("%y is not a field name or a function of a field", col);
                        }
                        exp_list += col;
                        break;

                    case NT_HASH:
                        if (!col.cop) {
                            throw "COLUMN-ERROR", sprintf("missing column operator in \"columns\" hash element "
                                "%d/%d; the \"columns\" select option must be assigned to a list of strings giving "
                                "the column names or a list of column operator hashes as returned from column "
                                "operator functions; this element is missing hash key \"cop\" giving the column "
                                "operator; keys provided: %y", $# + 1, column_names.size(), col.keys());
                        }
                        try {
                            string val = doColumnOperatorIntern(col.cop, col.arg, col.column);
                            exp_list += val;
                        } catch (hash<ExceptionInfo> ex) {
                            # rethrow exception with additional contextual information
                            throw ex.err, sprintf("%s: in \"columns\" hash element %d/%d: %s", get_ex_pos(ex), $# + 1,
                                column_names.size(), ex.desc), ex.arg;
                        }
                        break;

                    default:
                        throw "COLUMN-ERROR", sprintf("cannot process column value of type %y (%y)", col.type(), col);
                }
            }

            return foldl $1 + "," + $2, exp_list;
        } else {
            return foldl $1 + "," + $2, keys record_info.record_type;
        }
    }

    private string doColumnOperatorIntern(auto cop, auto arg, auto cve) {
        if (cve) {
            cve = getColumnExpressionIntern(cve);
        }

        if (cop.typeCode() != NT_STRING) {
            throw "SELECT-ERROR", sprintf("invalid column operator code %y; use column operator functions to "
                "create valid column specifications with supported column operators", cop);
        }

        *hash<auto> cmd = DefaultSoqlCopMap{cop};
        if (!cmd) {
            throw "SELECT-ERROR", sprintf("unknown column operator %y: expecting one of: %y", cop,
                keys DefaultSoqlCopMap);
        }

        if (cmd.arg) {
            string at = arg.type();
            switch (cmd.arg) {
                default: {
                    if (at != cmd.arg)
                        throw "SELECT-ERROR", sprintf("invalid argument to column operator %y; got type %y, "
                            "expecting %y", cop, at, cmd.arg);
                }
            }
        }

        if (cmd.dostring) {
            remove record_info.date_time_fields;
            remove record_info.date_fields;
        }

        if (!exists cve && !cmd.nocolumn && !cmd.columnargs) {
            throw "SELECT-ERROR", sprintf("column operator %y requires a column argument name but none was provided",
                cop);
        }

        return cmd.code(cve, arg);
    }

    private string getColumnExpressionIntern(auto cvc) {
        switch (cvc.typeCode()) {
            case NT_HASH:
                return doColumnOperatorIntern(cvc.cop, cvc.arg, cvc.column);
            case NT_STRING:
                if (!soql_is_field_expression(cvc)) {
                    throw "COLUMN-ERROR", sprintf("%y is not a field name or a function of a field", cvc);
                }
                return cvc;
        }
        throw "SELECT-ERROR", sprintf("column operator hash %y has an invalid \"column\" key; expecting a string "
            "column specification or a column operator description hash", cvc);
    }

    private string doWhereExpression(hash<auto> where_cond) {
        # Check if this is a DataProvider expression
        if (where_cond.exp) {
            return processExpressionArg(cast<hash<DataProviderExpression>>(where_cond));
        }

        if (!where_cond) {
            throw "WHERE-ERROR", "a condition has no field";
        }
        list<string> clauses;
        foreach hash<auto> i in (where_cond.pairIterator()) {
            clauses += doWhereExpressionIntern(i.key, i.value);
        }
        return foldl $1 + " and " + $2, clauses;
    }

    #! Processes a DataProvider expression argument and returns the SOQL string
    /** @param exp the expression to process
        @return the SOQL string for the expression
    */
    string processExpressionArg(hash<DataProviderExpression> exp) {
        *hash<auto> expinfo = SoqlExpressions{exp.exp};
        if (!expinfo) {
            throw "WHERE-ERROR", sprintf("expression references unknown operator %y; known operators: %y",
                exp.exp, keys SoqlExpressions);
        }

        # Handle logical operators (AND, OR, NOT) - pass all args to impl
        if (exp.exp == DP_OP_AND || exp.exp == DP_OP_OR || exp.exp == DP_SEARCH_OP_NOT) {
            if (exp.exp == DP_SEARCH_OP_NOT && exp.args.size() != 1) {
                throw "WHERE-ERROR", sprintf("expression %y requires 1 argument, but got %d", exp.exp,
                    exp.args.size());
            }
            foreach auto arg in (exp.args) {
                if (arg.typeCode() != NT_HASH || !arg.hasKey("exp")) {
                    throw "WHERE-ERROR", sprintf("argument %d of expression %y is not a condition (type %y)", $# + 1,
                        exp.exp, arg.type());
                }
            }
            return call_function_args(expinfo.impl, (self, exp.args));
        }

        # For comparison operators, first argument must be a field reference
        if (exp.args.size() < 1 || !(exp.args[0] instanceof hash<DataProviderFieldReference>)) {
            throw "WHERE-ERROR", sprintf("the first argument to expression %y must be a field reference",
                exp.exp);
        }
        hash<DataProviderFieldReference> field_ref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
        # the field is a field path, written with the nesting syntax of SOQL; a key with the separator cannot
        # be written in it
        *string field = AbstractDataProvider::getFieldPathName(field_ref.field, ".", field_ref.field_path);
        if (!exists field) {
            throw "WHERE-ERROR", sprintf("the field \"%s\" has a key with a dot, which SOQL cannot name",
                field_ref.field);
        }

        checkFieldName(field);

        # Validate argument count for comparison operators (need at least field + value)
        if (exp.exp != DP_SEARCH_OP_IN && exp.exp != SOQL_OP_NOT_IN && exp.exp != SOQL_OP_INCLUDES
                && exp.exp != SOQL_OP_EXCLUDES) {
            if (exp.args.size() < 2) {
                throw "WHERE-ERROR", sprintf("expression %y requires at least 2 arguments (field reference + value), "
                    "but got %d", exp.exp, exp.args.size());
            }
        }

        # For IN, NOT IN, INCLUDES, EXCLUDES operators, collect all values into a single list
        if (exp.exp == DP_SEARCH_OP_IN || exp.exp == SOQL_OP_NOT_IN || exp.exp == SOQL_OP_INCLUDES
                || exp.exp == SOQL_OP_EXCLUDES) {
            list<auto> values = ();
            for (int j = 1; j < exp.args.size(); ++j) {
                # If the argument is already a list, flatten it into values
                if (exp.args[j].typeCode() == NT_LIST) {
                    values += exp.args[j];
                } else {
                    push values, exp.args[j];
                }
            }
            return call_function_args(expinfo.impl, (self, field, values));
        }

        # Build args list: (self, field, value1, value2, ...)
        list<auto> impl_args = (self, field);
        for (int j = 1; j < exp.args.size(); ++j) {
            push impl_args, exp.args[j];
        }

        return call_function_args(expinfo.impl, impl_args);
    }

    private string doWhereExpressionIntern(string key, auto value) {
        if (value.typeCode() == NT_HASH && value.op) {
            *hash<auto> op = DefaultSoqlOpMap{value.op};
            if (!op) {
                throw "WHERE-ERROR", sprintf("operator hash for where cond key %y has unknown operator "
                    "%y: expecting one of: %y (operator hash: %y)", key, value.op, keys DefaultSoqlOpMap,
                    value);
            }
            # the key of conditions that are combined with "or" names no field
            if (value.op != SOQL_OP_OR) {
                checkFieldName(key);
            }
            string column_name;
            if (op.recursive) {
                column_name = doWhereExpressionIntern(key, value.arg);
            } else {
                column_name = key;
            }
            if (!op.no_process_arg) {
                value.arg = getArgValue(key, value.arg);
            }
            return op.code(self, column_name, value.arg);
        }

        checkFieldName(key);
        return sprintf("%s = %s", key, getArgValue(key, value));
    }

    #! Raises an error if the name cannot be used on the left side of a comparison
    private checkFieldName(string name) {
        if (!soql_is_field_expression(name)) {
            throw "WHERE-ERROR", sprintf("%y is not a field name or a function of a field", name);
        }
    }

    private string doDateTimeValue(string key, string type, auto value) {
        if (value.typeCode() == NT_STRING) {
            if (type == "time" && value =~ /^[0-9]+:/) {
                # add the start of the UNIX epoch to the time to parse it to a date value
                value = "1970-01-01T" + value;
            }
            if (value !~ /\A[0-9]{4}-?[0-9]{2}-?[0-9]{2}(?:[T ]?[0-9]{1,2}:?[0-9]{2}(?::?[0-9]{2}(?:\.[0-9]+)?)?)? ?(?:Z|[-+][0-9]{2}(?::?[0-9]{2})?(?::?[0-9]{2})?)?\z/) {
                throw "WHERE-ERROR", sprintf("the value for field %y is not a date or time", key);
            }
            value = date(value);
        }
        if (value.typeCode() != NT_DATE || value.relative()) {
            throw "WHERE-ERROR", sprintf("cannot convert value of type %y to a date for field %y", value.type(), key);
        }

        switch (type) {
            case "datetime":
                return value.format("YYYY-MM-DDTHH:mm:SSZ");
            case "date":
                return value.format("YYYY-MM-DD");
        }
        return value.format("HH:mm:SS.msZ");
    }

    #! Increments the row pointer when retrieving rows from a select statement; returns @ref True if there is a row to retrieve, @ref False if not
    /**
        @return @ref True if there is a row to retrieve, @ref False if not (no more rows to be retrieved)

        @note Exceptions could be thrown by the DBI driver when the statement is executed; see the relevant DBI driver
        docs for more information
    */
    private bool nextImpl() {
        if (ended) {
            return False;
        }
        while (!i.next()) {
            if (!next_page) {
                # a result with one page can be read again, as any list
                ended = pages.val();
                return False;
            }
            try {
                setPage(rest.restGet("query/" + next_page).body);
            } catch (hash<ExceptionInfo> ex) {
                # ensure that any error response body is included in the exception
                throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"status_code", "body"};
            }
        }
        return True;
    }

    #! Sets the records of a page of the result and the ID of the next one
    /** @throw SELECT-ERROR the server has more records, but does not name the next page as expected, or names one again
    */
    private setPage(auto body) {
        i = new ListHashIterator(body.records);
        remove next_page;
        if (body.done !== False && !exists body.nextRecordsUrl) {
            return;
        }
        # the request is always sent with the connection's own server and API version; only the ID of the page is used
        *string page;
        if (body.nextRecordsUrl.typeCode() == NT_STRING) {
            page = (body.nextRecordsUrl =~ x/\A\/services\/data\/v[0-9]+\.[0-9]+\/query\/([A-Za-z0-9]+(?:-[0-9]+)?)\z/)[0];
        }
        if (!page) {
            throw "SELECT-ERROR", sprintf("the server has more records of %y, but does not name the next page of them",
                name);
        }
        if (pages{page}) {
            throw "SELECT-ERROR", sprintf("the server names the same page of the records of %y again", name);
        }
        pages{page} = True;
        next_page = page;
    }
}
}
