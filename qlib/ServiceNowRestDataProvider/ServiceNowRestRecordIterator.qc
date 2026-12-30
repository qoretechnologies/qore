# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ServiceNowRestRecordIterator class definition

/** ServiceNowRestRecordIterator.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the ServiceNowRestDataProvider module
public namespace ServiceNowRestDataProvider {
#! Reads ServiceNow Table API records one page at a time
/** The Table API does not provide a snapshot. The iterator uses the requested order with
    \c sys_id as a tie breaker and follows offsets. Concurrent inserts, deletes or changes
    to sort fields can move records between pages. A changed total alone is allowed.

    @throw SEARCH-ERROR the server returns an invalid page, repeats a record within a page
    or across consecutive pages, or ends the results before the reported total
*/
public class ServiceNowRestRecordIterator inherits AbstractDataProviderRecordIterator<hash<auto>> {
    public {
        #! The operators of encoded queries
        /** The operators are those of the
            <a href="https://www.servicenow.com/docs/r/australia/platform-user-interface/r_OpAvailableFiltersQueries.html">operators
            available for filters and queries</a> and \c INSTANCEOF; nothing is between an operator and its value, so
            a value must not complete one of them

            @since %ServiceNowRestDataProvider 2.6
        */
        const EncodedQueryOperators = (
            "=", "!=", "<", "<=", ">", ">=", "GT_FIELD", "LT_FIELD", "GT_OR_EQUALS_FIELD", "LT_OR_EQUALS_FIELD",
            "SAMEAS", "NSAMEAS", "BETWEEN",
            "IN", "NOTIN", "NOT IN", "INSTANCEOF", "IN_HIERARCHY", "IN_HIERARCHY_DYNAMIC", "DYNAMIC",
            "LIKE", "NOTLIKE", "NOT LIKE", "STARTSWITH", "ENDSWITH",
            "EMPTY", "NOTEMPTY", "ISEMPTY", "ISNOTEMPTY", "EMPTYSTRING", "ANYTHING",
            "ON", "NOTON", "DATEPART", "RELATIVEGT", "RELATIVELT", "MORETHAN", "LESSTHAN",
            "VALCHANGES", "CHANGESFROM", "CHANGESTO", "DOESNOTHAVE", "EXCLUDING",
        );
    }

    private:internal {
        #! The REST client object for API calls
        ServiceNowRestClient::ServiceNowRestClientIo rest;

        #! current object name
        string name;

        #! Record info for the entity
        hash<ServiceNowRestRecordInfo> record_info;

        #! record iterator
        Qore::ListHashIterator i(());
        string query;
        int offset;
        *int total;
        bool more;
        *list<auto> previous_rows;
        bool repeated_single;
        hash<string, bool> previous_ids = {};
        bool hide_id;
        const PageSize = 1000;
    }

    #! creates the iterator
    /** @param rest the REST client connection
        @param name the name of the entity
        @param record_info record information describing the entity
        @param where_cond the where clause for the query, if any
        @param search_options search options; assumed to have already been processed for validity before this call
    */
    constructor(ServiceNowRestClient::ServiceNowRestClientIo rest, string name,
            hash<ServiceNowRestRecordInfo> record_info, *hash<auto> where_cond, *hash<auto> search_options)
            : AbstractDataProviderRecordIterator(search_options.requires_result, search_options.max_records,
                search_options.limit) {
        self.rest = rest;
        self.name = ServiceNowTableDataProvider::checkTableName(name);
        self.record_info = record_info;

        query = makeQuery(cast<*hash<DataProviderExpression>>(where_cond), search_options);
        offset = search_options.offset ?? 0;
        if (offset < 0 || (exists search_options.limit && search_options.limit < 0)) {
            throw "SEARCH-OPTION-ERROR", "limit and offset must be nonnegative";
        }
        if (!exists search_options.limit || search_options.limit) {
            fetchPage();
        }
    }

    private fetchPage() {
        more = False;
        int size = PageSize;
        if (getLimit() && getLimit() - getRecordCount() < size) {
            size = getLimit() - getRecordCount();
        }
        string uri = sprintf("table/%s?%s&sysparm_limit=%d&sysparm_offset=%d",
            encode_url(name, True), query, size, offset);
        try {
            auto resp = rest.restGet(uri);
            auto rows = resp.body.response.result ?? resp.body.result;
            # In XML a single result is a hash and an empty response has no result element.
            if (resp.headers."content-type" =~ /xml/i) {
                if (rows.typeCode() == NT_HASH) {
                    rows = (rows,);
                } else if (!exists rows) {
                    rows = ();
                }
            }
            if (rows.typeCode() != NT_LIST || rows.size() > size) {
                throw "SEARCH-ERROR", "invalid ServiceNow result page";
            }
            *string count_text = resp.headers."x-total-count";
            if (exists count_text) {
                if (count_text !~ /^[0-9]+$/) {
                    throw "SEARCH-ERROR", "invalid ServiceNow result count";
                }
                total = count_text.toInt();
            }
            # Bound memory to one page of IDs, even on an unlimited search.
            hash<string, bool> ids = {};
            foreach hash<auto> row in (rows) {
                if (row.sys_id) {
                    if (ids{row.sys_id} || previous_ids{row.sys_id}) {
                        throw "SEARCH-ERROR", "repeated record in ServiceNow search";
                    }
                    ids{row.sys_id} = True;
                }
            }
            previous_ids = ids;
            int next_offset = offset + rows.size();
            *list<auto> anonymous_rows;
            *string link = resp.headers.link;
            if (link && link =~ /rel\s*=\s*"?next\b/i) {
                # Use only the offset, never send credentials to a URL supplied in a header.
                *string off = (link =~ x/<[^>]*[?&]sysparm_offset=([0-9]+)(?:&[^>]*)?>\s*;\s*rel\s*=\s*"?next\b/i)[0];
                if (!off || off.toInt() <= offset || off.toInt() < next_offset || off.toInt() > offset + size) {
                    throw "SEARCH-ERROR", "invalid ServiceNow next page offset";
                }
                next_offset = off.toInt();
                more = True;
            } else if (exists total) {
                more = next_offset < total;
                if ((!rows && more) || (rows && next_offset > total)) {
                    throw "SEARCH-ERROR", "incomplete ServiceNow result";
                }
            } else {
                # With no page metadata even a short page can reflect a server-side cap.
                # Without IDs or pagination metadata, compare whole raw pages. Two
                # singleton pages can legitimately project the same value.
                if (rows && !getLimit() && !ids) {
                    bool repeated = rows == previous_rows;
                    if (repeated && (rows.size() > 1 || repeated_single)) {
                        throw "SEARCH-ERROR", "repeated ServiceNow page without sys_id or pagination metadata";
                    }
                    repeated_single = repeated;
                    anonymous_rows = rows;
                }
                more = rows.size() > 0;
            }
            previous_rows = anonymous_rows;
            if (!previous_rows) {
                repeated_single = False;
            }
            offset = next_offset;
            i = new ListHashIterator(rows);
        } catch (hash<ExceptionInfo> ex) {
            hash<auto> arg = ex.arg.typeCode() == NT_HASH ? get_exception_arg_hash(ex.arg) : {};
            rethrow ex.err, ex.desc, arg + {"query": query};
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
        # value may be NOTHING in case referenced columns do not exist; copy into hash<auto!> so
        # converting string fields to date/bool/int never fails on a string-narrowed JSON hash
        hash<auto!> rv = {};
        if (*hash<auto> raw = i.getValue()) {
            rv += raw;
            if (hide_id) {
                remove rv.sys_id;
            }
        }
        # convert JSON strings to native Qore date/time values: glide_date_time is in UTC (fixed offset 0),
        # while glide_date keeps its own calendar day
        TimeZone utc(0);
        foreach string f in (keys record_info.date_time_fields) {
            if (rv{f}.val()) {
                if (record_info.field_types{f} == "glide_date") {
                    rv{f} = date(rv{f});
                } else {
                    rv{f} = rv{f}.typeCode() == NT_DATE ? utc.date(cast<date>(rv{f})) : utc.date(string(rv{f}));
                }
            }
        }
        # convert JSON strings to native boolean values
        map rv{$1} = rv{$1} == "true" ? True : False, keys record_info.bool_fields, rv{$1}.val();
        # convert JSON strings to native int values
        map rv{$1} = rv{$1}.toInt(), keys record_info.int_fields, rv{$1}.val();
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

    /*
    #! Returns "or" clauses
    string getOrClause(list<auto> arglist) {
        list<auto> l = map $1, (map doWhereExpression($1), arglist), $1;
        return l ? (foldl $1 + "^OR" + $2, l) : "";
    }
    */

    #! Returns the filter for a request
    *string makeQuery(*hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        string filter = "sysparm_exclude_reference_link=true";
        if (search_options.columns) {
            filter += "&sysparm_fields=" + getColumnNames(search_options.columns);
            if (!inlist("sys_id", search_options.columns)) {
                filter += ",sys_id";
                hide_id = True;
            }
        }
        list<string> terms = ();
        if (where_cond) {
            terms += doWhereExpression(where_cond, search_options);
        }
        if (search_options.orderby) {
            terms += getOrderBy(search_options.orderby, "ORDERBY");
        }
        if (search_options.orderbydesc) {
            terms += getOrderBy(search_options.orderbydesc, "ORDERBYDESC");
        }
        if (!inlist("ORDERBYsys_id", terms) && !inlist("ORDERBYDESCsys_id", terms)) {
            terms += "ORDERBYsys_id";
        }
        return filter + "&sysparm_query=" + terms.join("^");
    }

    #! Returns the record description, if available
    /** @return the record type of the iterator
    */
    *hash<string, DataProvider::AbstractDataField> getRecordType() {
        return record_info.record_type;
    }

    private list<string> getOrderBy(softlist<string> coll, string op) {
        return map op + $1, coll, checkColumnName($1);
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
                        exp_list += checkFieldText("COLUMN-ERROR", col);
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

    private string doWhereExpression(hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        return processExpressionArg(where_cond);
    }

    #! Processes a DataProvider expression argument and returns the ServiceNow query string
    /** @param exp the expression to process
        @return the ServiceNow query string for the expression

        @note ServiceNow Nesting Limitation:
        ServiceNow's encoded query syntax uses \c "^" for AND and \c "^OR" for OR, where AND has higher
        precedence than OR.  This means:
        - \c "a^b^ORc^d" is interpreted as \c "(a AND b) OR (c AND d)" - works correctly
        - \c "a^ORb^c" is interpreted as \c "a OR (b AND c)" - NOT \c "(a OR b) AND c"

        Therefore, \c OR(AND(...), AND(...)) expressions work correctly, but \c AND(OR(...), ...) expressions
        cannot be correctly represented in ServiceNow's query syntax.  This method validates the expression
        tree and throws an exception if an unsupported nesting pattern is detected.

        Supported patterns:
        - Simple comparisons: \c field=value
        - AND at top level: \c AND(comp1, comp2, ...)
        - OR at top level: \c OR(comp1, comp2, ...)
        - OR containing AND children: \c OR(AND(a, b), AND(c, d)) -> \c "a^b^ORc^d"

        Unsupported patterns:
        - AND containing OR children: \c AND(OR(a, b), c) - would be misinterpreted
    */
    string processExpressionArg(hash<DataProviderExpression> exp) {
        *hash<auto> expinfo = ServiceNowTableDataProvider::Expressions{exp.exp};
        if (!expinfo) {
            throw "WHERE-ERROR", sprintf("expression references unknown operator %y; known operators: %y",
                exp.exp, keys ServiceNowTableDataProvider::Expressions);
        }

        # Handle logical operators (AND, OR) - process recursively
        if (exp.exp == DP_OP_AND) {
            if (!exists exp.args || !exp.args.size()) {
                # Empty AND is always true - return a tautology
                return "sys_id!=NULL";
            }
            # Validate: AND cannot contain OR children due to ServiceNow precedence rules
            # ServiceNow interprets "a^ORb^c" as "a OR (b AND c)", not "(a OR b) AND c"
            foreach hash<DataProviderExpression> child in (exp.args) {
                if (child.exp == DP_OP_OR) {
                    throw "WHERE-ERROR", "ServiceNow does not support AND expressions containing OR "
                        "children; the query 'AND(OR(a, b), c)' cannot be correctly represented in "
                        "ServiceNow's encoded query syntax due to operator precedence (AND binds tighter "
                        "than OR). Consider restructuring your query or using OR(AND(...), AND(...)) "
                        "instead, which is supported.";
                }
            }
            list<string> clauses = map processExpressionArg($1), exp.args;
            return foldl $1 + "^" + $2, clauses;
        }
        if (exp.exp == DP_OP_OR) {
            if (!exists exp.args || !exp.args.size()) {
                # Empty OR is always false - return a contradiction
                return "sys_id=NULL";
            }
            # OR containing AND children is supported: "a^b^ORc^d" = "(a AND b) OR (c AND d)"
            list<string> clauses = map processExpressionArg($1), exp.args;
            return foldl $1 + "^OR" + $2, clauses;
        }

        # For comparison operators, first argument must be a field reference
        if (exp.args.size() < 1 || !(exp.args[0] instanceof hash<DataProviderFieldReference>)) {
            throw "WHERE-ERROR", sprintf("the first argument to expression %y must be a field reference",
                exp.exp);
        }
        hash<DataProviderFieldReference> field_ref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
        # the field is a field path, written with the nesting syntax of ServiceNow; a key with the separator cannot
        # be written in it
        *string column = AbstractDataProvider::getFieldPathName(field_ref.field, ".", field_ref.field_path);
        if (!exists column) {
            throw "WHERE-ERROR", sprintf("the field \"%s\" has a key with a dot, which ServiceNow cannot name",
                field_ref.field);
        }

        checkFieldText("WHERE-ERROR", column);

        switch (exp.exp) {
            case QUERY_OP_ISEMPTY:
            case QUERY_OP_ISNOTEMPTY:
                return call_function_args(expinfo.impl, (column,));

            case QUERY_OP_IN:
            case QUERY_OP_NOTIN: {
                # all values are given to the operator in one list
                list<string> values = ();
                for (int j = 1; j < exp.args.size(); ++j) {
                    if (exp.args[j].typeCode() == NT_LIST) {
                        map values += getArgValue(column, $1, True), exp.args[j];
                    } else {
                        values += getArgValue(column, exp.args[j], True);
                    }
                }
                return getComparison(expinfo.impl, column, values);
            }
        }

        if (exp.args.size() != 2) {
            throw "WHERE-ERROR", sprintf("operator %y requires a field and one value; got %d argument%s", exp.exp,
                exp.args.size(), exp.args.size() == 1 ? "" : "s");
        }
        bool text = exp.exp == QUERY_OP_LIKE || exp.exp == QUERY_OP_NOTLIKE || exp.exp == QUERY_OP_STARTSWITH
            || exp.exp == QUERY_OP_ENDSWITH;
        return getComparison(expinfo.impl, column, getArgValue(column, exp.args[1], False, text));
    }

    #! Returns a comparison in an encoded query
    /** @param impl the code that writes the comparison
        @param column the name of the field
        @param arg the encoded value or the list of encoded values

        @return the comparison

        @throw WHERE-ERROR the operator and the start of the value read as a longer operator; there is nothing between
        an operator and its value in an encoded query
    */
    private string getComparison(code impl, string column, auto arg) {
        string rv = call_function_args(impl, (column, arg));
        # the field and the operator without a value
        string start = call_function_args(impl, (column, ""));
        if (rv.equalPartial(start)) {
            string op = start.substr(column.length());
            string text = decode_url(rv).substr(column.length()).upr();
            foreach string other in (EncodedQueryOperators) {
                if (other.length() > op.length() && other.equalPartial(op) && text.equalPartial(other)) {
                    throw "WHERE-ERROR", sprintf("the value for field %y with the operator %y would be read as the "
                        "operator %y by ServiceNow", column, op, other);
                }
            }
        }
        return rv;
    }

    private string doWhereExpression(auto arg) {
        throw "WHERE-ERROR", sprintf("argument for where cond has type %y (%y); expecting an operator expression",
            arg.fullType(), arg);
    }

    #! Returns a value as it is written in an encoded query
    /** @param key the name of the field that the value is compared with
        @param value the value
        @param element the value is an element of a list of values
        @param text the value is a part of a text, as for the \c LIKE operator; it does not need the type of the field

        @return the text of the value, encoded for use in a URI query

        @throw WHERE-ERROR the value does not have the type of the field, or it cannot be written as one value: encoded
        queries have no escape character for \c "^" and \c "," in a value according to the
        <a href="https://servicenow.github.io/sdk/guides/encoded-query-guide">guide to encoded queries</a> of
        ServiceNow, so a text with \c "^" (or with a comma in a list) would be read as more than one condition (or
        value)

        @since %ServiceNowRestDataProvider 2.6
    */
    string getArgValue(string key, auto value, bool element = False, bool text = False) {
        string str = getValueText(key, value, text);
        if (str.find("^") >= 0) {
            throw "WHERE-ERROR", sprintf("the value for field %y has the character \"^\", which separates the conditions "
                "of a ServiceNow query and cannot be escaped", key);
        }
        if (element && (str == "" || str.find(",") >= 0)) {
            throw "WHERE-ERROR", sprintf("the list of values for field %y has an element that %s; a comma separates the "
                "values in a ServiceNow query and cannot be escaped", key, str == "" ? "is empty" : "has a comma");
        }
        # an element or value that starts with this prefix is run as a script by the server and is not compared
        if (str =~ /^\s*javascript:/i) {
            throw "WHERE-ERROR", sprintf("the value for field %y starts with \"javascript:\", which ServiceNow runs as a "
                "script instead of comparing it", key);
        }
        return encode_url(str, True);
    }

    #! Returns the text of a value compared with the given field, before any encoding
    private string getValueText(string key, auto value, bool text) {
        *string type = text ? "string" : record_info.field_types{key};
        switch (type) {
            case "integer":
            case "longint":
                switch (value.typeCode()) {
                    case NT_INT:
                        return value.toString();
                    case NT_FLOAT:
                    case NT_NUMBER:
                        *string str = DataProvider::getIntegerText(value);
                        # the text "0" is false in a condition
                        if (exists str) {
                            return str;
                        }
                        break;
                    case NT_STRING:
                        # the service could read a number outside the range of a float as infinity
                        if (value =~ /^[-+]?[0-9]+\z/ && !DataProvider::isOutsideFloatRange(value)) {
                            return value;
                        }
                        break;
                }
                break;

            case "float":
            case "double":
            case "decimal":
                switch (value.typeCode()) {
                    case NT_INT:
                    case NT_FLOAT:
                    case NT_NUMBER:
                        return getNumberText(key, value);
                    case NT_STRING:
                        *string str = DataProvider::getNumberText(value);
                        # the text "0" is false in a condition
                        if (exists str) {
                            return str;
                        }
                        break;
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

            case "glide_date_time":
            case "glide_date":
                switch (value.typeCode()) {
                    case NT_DATE:
                        if (!value.relative()) {
                            return type == "glide_date"
                                ? value.format("YYYY-MM-DD")
                                : (new TimeZone(0)).date(value).format("YYYY-MM-DD HH:mm:SS");
                        }
                        break;
                    case NT_STRING:
                        if (value =~ /^[0-9]{4}-[0-9]{2}-[0-9]{2}( [0-9]{2}:[0-9]{2}:[0-9]{2})?\z/) {
                            return value;
                        }
                        # accept ISO-8601 date/time strings (with or without seconds) and format in UTC for
                        # glide_date_time or calendar day for glide_date; strings without a timezone offset mean UTC
                        if (value =~ /^[0-9]{4}-[0-9]{2}-[0-9]{2}[Tt][0-9]{2}:[0-9]{2}(:[0-9]{2}(\.[0-9]+)?)?([Zz]|[+-][0-9]{2}:?[0-9]{2})?\z/) {
                            try {
                                TimeZone utc(0);
                                date d = utc.date(value);
                                if (!d.relative()) {
                                    return type == "glide_date"
                                        ? d.format("YYYY-MM-DD")
                                        : utc.date(d).format("YYYY-MM-DD HH:mm:SS");
                                }
                            } catch () {
                                # invalid calendar date/time falls through to WHERE-ERROR
                            }
                        }
                        break;
                }
                break;

            default:
                # a text, or a field whose type is not known here, such as a field of a referenced record
                switch (value.typeCode()) {
                    case NT_STRING:
                        return convert_encoding(value, "UTF-8");
                    case NT_INT:
                    case NT_FLOAT:
                    case NT_NUMBER:
                        return getNumberText(key, value);
                    case NT_BOOLEAN:
                        return value ? "true" : "false";
                    case NT_DATE:
                        if (!value.relative()) {
                            return value.format("YYYY-MM-DD HH:mm:SS");
                        }
                        break;
                }
                break;
        }
        throw "WHERE-ERROR", sprintf("field %y of type %y cannot be compared with this value of type %y", key,
            type ?? "unknown", value.type());
    }

    #! Returns the digits of a number, without an exponent
    private string getNumberText(string key, auto value) {
        *string str = DataProvider::getNumberText(value);
        if (!exists str) {
            throw "WHERE-ERROR", sprintf("field %y cannot be compared with a number that is not finite or is outside "
                "the range of a float", key);
        }
        return str;
    }

    #! Checks the name of a field in a query: letters, digits and underscores, with dots in a path
    private string checkFieldText(string err, string name) {
        if (name !~ /^[A-Za-z0-9_]+(\.[A-Za-z0-9_]+)*\z/) {
            throw err, sprintf("%y is not the name of a ServiceNow field", name);
        }
        return name;
    }

    #! Increments the row pointer when retrieving rows from a select statement
    /**
        @return @ref True if there is a row to retrieve, @ref False if not (no more rows to be retrieved)

        @note Exceptions could be thrown by the DBI driver when the statement is executed; see the relevant DBI driver
        docs for more information
    */
    private bool nextImpl() {
        while (!i.next()) {
            if (!more) {
                return False;
            }
            fetchPage();
        }
        return True;
    }

    private lastRecordImpl() {
        more = False;
    }
}
}
