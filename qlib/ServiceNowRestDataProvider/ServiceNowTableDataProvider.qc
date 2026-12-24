# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ServiceNowRestDataProvider module definition

/** ServiceNowTableDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! contains ServiceNow object record information
hashdecl ServiceNowRestRecordInfo {
    #! The record type for the object
    hash<string, AbstractDataField> record_type;

    #! The original field type names
    hash<string, string> field_types;

    #! Hash of date/time fields for this record
    hash<string, bool> date_time_fields;

    #! Hash of boolean fields for this record
    hash<string, bool> bool_fields;

    #! Hash of integer fields for this record
    hash<string, bool> int_fields;
}

#! The ServiceNowTableDataProvider data provider class
public class ServiceNowTableDataProvider inherits ServiceNowRestDataProviderBase {
    public {
        #! Current object name
        string name;

        #! Access description
        hash<auto> access;

        #! Metadata description
        hash<auto> meta;

        #! Provider info
        # a plain hash is added, so that the members that are not given keep the values of the base info; a table
        # provider has no children
        const ProviderInfo = cast<hash<DataProviderInfo>>(ServiceNowRestDataProvider::ProviderInfo - "constructor_options"
                + {
            "supports_children": False,
            "children_can_support_records": False,
            "search_options": GenericRecordSearchOptions{"requires_result", "max_records"} + {
                "columns": <DataProviderOptionInfo>{
                    "display_name": "Columns",
                    "short_desc": "Columns to include in the output of the query",
                    "type": AbstractDataProviderTypeMap."auto",
                    "desc": "Columns to include in the output of the query; `select` argument for the query expression",
                },
                "limit": <DataProviderOptionInfo>{
                    "display_name": "Limit",
                    "short_desc": "The maximum number of records to return",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "The maximum number of records to return",
                },
                "offset": <DataProviderOptionInfo>{
                    "display_name": "Offset",
                    "short_desc": "The offset in the record list for records to return",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "The offset in the record list for records to return",
                },
                "groupby": <DataProviderOptionInfo>{
                    "display_name": "Group by",
                    "short_desc": "Field(s) to group results by",
                    "type": new QoreListDataType(new Type("softlist<auto>")),
                    "desc": "Field(s) to group results by in case there are aggregate expressions in the query; the "
                        "`GROUPBY` argument for the query expression",
                },
                "orderby": <DataProviderOptionInfo>{
                    "display_name": "Order by",
                    "short_desc": "Fields to order the query result by",
                    "type": new QoreListDataType(new Type("softlist<string>")),
                    "desc": "Fields to order the query result by; the `ORDERBY` argument for the query expression",
                },
                "orderbydesc": <DataProviderOptionInfo>{
                    "display_name": "Order by descending",
                    "short_desc": "Fields to order the query result in descending order by",
                    "type": new QoreListDataType(new Type("softlist<string>")),
                    "desc": "Fields to order the query result in descending order by; the `ORDERBYDESC` argument for "
                        "the query expression",
                },
            },
        });

        #! System columns
        const SysColumns = {
            "sys_created_by": {
                "internal_type": {
                    "value": "string",
                }
            },
            "sys_created_on": {
                "internal_type": {
                    "value": "glide_date_time",
                }
            },
            "sys_updated_by": {
                "internal_type": {
                    "value": "string",
                }
            },
            "sys_updated_on": {
                "internal_type": {
                    "value": "glide_date_time",
                }
            },
        };

        #! Supported expressions
        const Expressions = {
            DP_OP_AND: {
                "exp": AbstractDataProvider::GenericExpressions{DP_OP_AND},
                # AND is handled specially in the iterator - this impl is for nested AND which is supported
                "impl": "and",
            },
            DP_OP_OR: {
                "exp": AbstractDataProvider::GenericExpressions{DP_OP_OR},
                # OR is handled specially in the iterator using ^OR syntax
                "impl": "or",
            },
            QUERY_OP_EQ: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_EQ}, QUERY_OP_EQ),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s=%s", cn, arg);
                },
            },
            QUERY_OP_NE: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_NE}, QUERY_OP_NE),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s!=%s", cn, arg);
                },
            },
            QUERY_OP_LT: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_LT}, QUERY_OP_LT),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s<%s", cn, arg);
                },
            },
            QUERY_OP_LE: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_LE}, QUERY_OP_LE),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s<=%s", cn, arg);
                },
            },
            QUERY_OP_GT: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_GT}, QUERY_OP_GT),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s>%s", cn, arg);
                },
            },
            QUERY_OP_GE: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_GE}, QUERY_OP_GE),
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%s>=%s", cn, arg);
                },
            },
            QUERY_OP_IN: {
                "exp": sym(AbstractDataProvider::GenericExpressions{DP_SEARCH_OP_IN}, QUERY_OP_IN),
                "impl": string sub (string cn, auto arg) {
                    if (arg.typeCode() == NT_LIST && !arg.size()) {
                        # Empty IN list means no match possible
                        return "sys_id=NULL";
                    }
                    return sprintf("%sIN%s", cn, (foldl $1 + "," + $2, arg));
                },
            },
            QUERY_OP_NOTIN: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_NOTIN,
                    "display_name": "notin",
                    "short_desc": "An expression with the ServiceNow 'notin' operator",
                    "desc": "An expression with the ServiceNow 'notin' operator",
                    "symbol": "NOTIN",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType, DataProviderSignatureListValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    if (arg.typeCode() == NT_LIST && !arg.size()) {
                        # Empty NOTIN list means all values match
                        return "sys_id!=NULL";
                    }
                    return sprintf("%sNOTIN%s", cn, (foldl $1 + "," + $2, arg));
                },
            },
            QUERY_OP_LIKE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_LIKE,
                    "display_name": "like",
                    "short_desc": "An expression with the ServiceNow 'like' operator",
                    "desc": "An expression with the ServiceNow 'like' operator",
                    "symbol": "LIKE",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType, DataProviderSignatureStringValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sLIKE%s", cn, arg);
                },
            },
            QUERY_OP_NOTLIKE: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_NOTLIKE,
                    "display_name": "notlike",
                    "short_desc": "An expression with the ServiceNow 'notlike' operator",
                    "desc": "An expression with the ServiceNow 'notlike' operator",
                    "symbol": "NOTLIKE",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType, DataProviderSignatureStringValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sNOTLIKE%s", cn, arg);
                },
            },
            QUERY_OP_STARTSWITH: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_STARTSWITH,
                    "display_name": "like",
                    "short_desc": "An expression with the ServiceNow 'startswith' operator",
                    "desc": "An expression with the ServiceNow 'startswith' operator",
                    "symbol": "STARTSWITH",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType, DataProviderSignatureStringValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sSTARTSWITH%s", cn, arg);
                },
            },
            QUERY_OP_ENDSWITH: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_ENDSWITH,
                    "display_name": "endswith",
                    "short_desc": "An expression with the ServiceNow 'endswith' operator",
                    "desc": "An expression with the ServiceNow 'endswith' operator",
                    "symbol": "ENDSWITH",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType, DataProviderSignatureStringValueType),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sENDSWITH%s", cn, arg);
                },
            },
            QUERY_OP_ISEMPTY: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_ISEMPTY,
                    "display_name": "isempty",
                    "short_desc": "An expression with the ServiceNow 'isempty' operator",
                    "desc": "An expression with the ServiceNow 'isempty' operator",
                    "symbol": "ISEMPTY",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType,),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sISEMPTY", cn);
                },
            },
            QUERY_OP_ISNOTEMPTY: {
                "exp": <DataProviderExpressionInfo>{
                    "type": DET_Operator,
                    "name": QUERY_OP_ISNOTEMPTY,
                    "display_name": "isnotempty",
                    "short_desc": "An expression with the ServiceNow 'isnotempty' operator",
                    "desc": "An expression with the ServiceNow 'isnotempty' operator",
                    "symbol": "ISNOTEMPTY",
                    "groups": "Comparison",
                    "args": (DataProviderSignatureFieldType,),
                    "return_type": AbstractDataProviderTypeMap."bool",
                },
                "impl": string sub (string cn, auto arg) {
                    return sprintf("%sISNOTEMPTY", cn);
                },
            },
        };
    }

    private {
        #! Record info for the table
        hash<ServiceNowRestRecordInfo> record_info();

        #! URI path prefix
        string uri_path = "table/";
    }

    #! Creates the object from the arguments
    constructor(ServiceNowRestClientIo rest, string name, hash<auto> access, hash<auto> meta)
            : ServiceNowRestDataProviderBase(rest){
        self.name = name;
        self.access = access;
        self.meta = SysColumns + meta;
        uri_path += encode_url(name, True);
        getRecordInfoIntern();
    }

    #! Returns the data provider name
    string getName() {
        return name;
    }

    #! Returns the data provider description
    string getDesc() {
        return sprintf("ServiceNow table %y", name);
    }

    private *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return record_info.record_type;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private DataProvider::AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
       return new ServiceNowRestRecordIterator(rest, name, record_info, where_cond, search_options);
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        hash<DataProviderInfo> rv = ProviderInfo;
        if (record_info.record_type) {
            rv += {
                "has_record": True,
                "supports_read": access.read_access,
                "supports_native_search": True,
                "supports_update": access.update_access,
                # NOTE delete_access seems to always be False, while records can still be deleted
                "supports_delete": access.create_access,
                "supports_create": access.create_access,
                "supports_search_expressions": True,
                "expressions": (map {$1.key: $1.value.exp}, Expressions.pairIterator()),
            };
        }
        return rv;
    }

    #! Creates the given record to the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider with the \c "id" field of the new record

        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        # the id is returned in the "id" field in the response; the exception argument of an error response
        # includes the response
        hash<auto> resp = rest.restPost(uri_path, rec);

        *string new_key = resp.body.response.result.sys_id;
        if (!new_key) {
            throw "SERVICENOW-RECORD-CREATE-ERROR", sprintf("failed to find new row ID in response: %y",
                resp.body.response.result);
        }
        return resp.body.response.result;
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record(s) to be updated
        @param search_options the update options after processing by validateSearchOptions()

        @return the number of records updated
    */
    private int updateRecordsImpl(hash<auto> set, hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        list<string> ids = selectRecordIdsForMutation(where_cond, search_options);
        int count = 0;
        foreach string id in (ids) {
            updateSingleRecord(id, set);
            ++count;
        }
        return count;
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the delete options after processing by validateSearchOptions()

        @return the number of records deleted
    */
    private int deleteRecordsImpl(*hash<DataProviderExpression> where_cond, *hash<auto> search_options) {
        list<string> ids = selectRecordIdsForMutation(where_cond, search_options);
        int count = 0;
        foreach string id in (ids) {
            deleteSingleRecord(id);
            ++count;
        }
        return count;
    }

    #! Selects record sys_ids for update or delete using strict condition validation
    private list<string> selectRecordIdsForMutation(*hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        if (!where_cond) {
            throw "WHERE-ERROR", "ServiceNow update and delete require a non-empty search condition";
        }
        if (exists search_options.limit && search_options.limit < 0) {
            throw "SEARCH-OPTION-ERROR", sprintf("invalid negative limit %d", search_options.limit);
        }
        if (exists search_options.offset && search_options.offset < 0) {
            throw "SEARCH-OPTION-ERROR", sprintf("invalid negative offset %d", search_options.offset);
        }

        string safe_query = buildSafeMutationQuery(where_cond);
        if (exists search_options.limit && !search_options.limit) {
            return ();
        }

        list<string> query_parts = (safe_query,);
        if (search_options.orderby) {
            list<string> cols = validateMutationColumns(search_options.orderby);
            if (cols) {
                push query_parts, "ORDERBY" + cols.join(",");
            }
        }
        if (search_options.orderbydesc) {
            list<string> cols = validateMutationColumns(search_options.orderbydesc);
            if (cols) {
                push query_parts, "ORDERBYDESC" + cols.join(",");
            }
        }
        if (search_options.groupby) {
            list<string> cols = validateMutationColumns(search_options.groupby);
            if (cols) {
                push query_parts, "GROUPBY" + cols.join(",");
            }
        }

        string filter = "sysparm_exclude_reference_link=true&sysparm_suppress_pagination_header=true"
            "&sysparm_fields=sys_id&sysparm_query=" + encode_url(query_parts.join("^"), True);
        if (exists search_options.limit && search_options.limit > 0) {
            filter += sprintf("&sysparm_limit=%d", search_options.limit);
        }
        if (exists search_options.offset && search_options.offset > 0) {
            filter += sprintf("&sysparm_offset=%d", search_options.offset);
        }

        string uri = uri_path + "?" + filter;
        *softlist<auto> rows = rest.restGet(uri).body.response.result;
        list<string> ids = ();
        foreach auto row in (rows) {
            if (row.typeCode() == NT_HASH && row.sys_id.typeCode() == NT_STRING && row.sys_id.val()) {
                push ids, row.sys_id;
            }
        }
        return ids;
    }

    #! Validates plain column names on this table for mutation orderby/groupby options
    private list<string> validateMutationColumns(softlist<auto> coll) {
        list<string> cols = ();
        foreach auto c in (coll) {
            if (c.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("invalid column of type %y (%y)", c.fullType(), c);
            }
            validatePlainTableField(c);
            push cols, c;
        }
        return cols;
    }

    #! Validates that a column name is a known plain field of this table (no dotted paths)
    private validatePlainTableField(string col) {
        if (!col.val()) {
            throw "WHERE-ERROR", "field name cannot be empty";
        }
        if (col.find(".") >= 0) {
            throw "WHERE-ERROR", sprintf("linked field path %y is not allowed for ServiceNow update or delete", col);
        }
        if (col !~ /^[A-Za-z_][A-Za-z0-9_]*$/) {
            throw "WHERE-ERROR", sprintf("invalid ServiceNow field name %y", col);
        }
        if (!record_info.record_type.hasKey(col) && col != "sys_id") {
            throw "WHERE-ERROR", sprintf("unknown ServiceNow field %y; known fields: %y", col,
                keys record_info.record_type);
        }
    }

    #! Builds a safe ServiceNow encoded query for update or delete (accepts only ==, in, and AND)
    private string buildSafeMutationQuery(hash<DataProviderExpression> exp) {
        if (exp.exp == DP_OP_AND) {
            if (!exists exp.args || !exp.args.size()) {
                throw "WHERE-ERROR", "empty AND condition is not allowed for ServiceNow update or delete";
            }
            list<string> parts = ();
            foreach auto child in (exp.args) {
                if (!(child instanceof hash<DataProviderExpression>)) {
                    throw "WHERE-ERROR", sprintf("AND requires expression arguments; got %y", child.fullType());
                }
                push parts, buildSafeMutationQuery(cast<hash<DataProviderExpression>>(child));
            }
            return parts.join("^");
        }

        if (exp.exp != QUERY_OP_EQ && exp.exp != QUERY_OP_IN) {
            throw "WHERE-ERROR", sprintf("operator %y is not allowed for ServiceNow update or delete; only "
                "'==', 'in', and 'and' are accepted", exp.exp);
        }

        if (exp.args.size() != 2 || !(exp.args[0] instanceof hash<DataProviderFieldReference>)) {
            throw "WHERE-ERROR", sprintf("operator %y requires a field reference and a value", exp.exp);
        }
        hash<DataProviderFieldReference> fref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
        if (fref.field_path.val()) {
            throw "WHERE-ERROR", sprintf("linked field path %y is not allowed for ServiceNow update or delete",
                fref.field);
        }
        validatePlainTableField(fref.field);
        string col = fref.field;

        if (exp.exp == QUERY_OP_EQ) {
            if (exp.args[1].typeCode() == NT_LIST) {
                throw "WHERE-ERROR", "operator '==' does not accept a list value";
            }
            return sprintf("%s=%s", col, formatSafeMutationValue(col, exp.args[1]));
        }

        # QUERY_OP_IN: only a single-element list is accepted in this release (multi-element IN is refused)
        if (exp.args[1].typeCode() != NT_LIST || exp.args[1].size() != 1) {
            throw "WHERE-ERROR", sprintf("operator 'in' requires a single-element list for ServiceNow update or "
                "delete; got %d elements", exp.args[1].typeCode() == NT_LIST ? exp.args[1].size() : 0);
        }
        string v = formatSafeMutationValue(col, exp.args[1][0]);
        if (v.find(",") >= 0) {
            throw "WHERE-ERROR", sprintf("comma in 'in' list value %y is not allowed for ServiceNow update or "
                "delete", v);
        }
        return sprintf("%sIN%s", col, v);
    }

    #! Formats and validates a plain value for a safe ServiceNow mutation query
    private string formatSafeMutationValue(string col, auto val) {
        if (!exists val || val.typeCode() == NT_NULL) {
            throw "WHERE-ERROR", sprintf("unset or NULL value is not allowed for field %y in ServiceNow update or "
                "delete", col);
        }
        int tc = val.typeCode();
        if (tc == NT_HASH || tc == NT_OBJECT || tc == NT_LIST || tc == NT_BINARY) {
            throw "WHERE-ERROR", sprintf("unsupported value of type %y for field %y in ServiceNow update or delete",
                val.fullType(), col);
        }
        *string raw_type = meta{col}.internal_type.value;
        if (tc == NT_DATE || record_info.date_time_fields{col}
                || raw_type == "glide_date" || raw_type == "glide_date_time") {
            throw "WHERE-ERROR", sprintf("date values and date fields (%y) are not allowed for ServiceNow update or "
                "delete", col);
        }

        string s;
        if (record_info.bool_fields{col} || raw_type == "boolean") {
            if (tc == NT_BOOLEAN) {
                s = val ? "true" : "false";
            } else if (tc == NT_STRING && (val == "true" || val == "false")) {
                s = val;
            } else {
                throw "WHERE-ERROR", sprintf("invalid boolean value %y for field %y; expected True, False, "
                    "\"true\", or \"false\"", val, col);
            }
        } else if (record_info.int_fields{col} || raw_type == "integer") {
            if (tc == NT_INT) {
                s = sprintf("%d", val);
            } else if (tc == NT_STRING && val =~ /^[+-]?[0-9]+$/) {
                s = val;
            } else {
                throw "WHERE-ERROR", sprintf("invalid integer value %y for field %y", val, col);
            }
        } else if (raw_type == "float" || raw_type == "double" || raw_type == "decimal"
                || raw_type == "currency" || raw_type == "price" || tc == NT_FLOAT || tc == NT_NUMBER) {
            s = formatExactDecimal(val, col);
        } else if (tc == NT_BOOLEAN) {
            s = val ? "true" : "false";
        } else if (tc == NT_INT) {
            s = sprintf("%d", val);
        } else if (tc == NT_STRING) {
            s = val;
        } else {
            throw "WHERE-ERROR", sprintf("unsupported value of type %y for field %y", val.fullType(), col);
        }

        if (!s.val()) {
            throw "WHERE-ERROR", sprintf("empty value is not allowed for field %y in ServiceNow update or delete", col);
        }
        if (s.find("\0") >= 0) {
            throw "WHERE-ERROR", sprintf("NUL byte in value for field %y is not allowed", col);
        }
        if (s.find("^") >= 0) {
            throw "WHERE-ERROR", sprintf("'^' in value %y for field %y is not allowed: ServiceNow provides no "
                "escape character for '^' in encoded queries", s, col);
        }
        if (s =~ /^\s*javascript:/i) {
            throw "WHERE-ERROR", sprintf("value %y starting with 'javascript:' is not allowed for field %y", s, col);
        }
        if (s =~ /^[=!<>]/) {
            throw "WHERE-ERROR", sprintf("value %y starting with an operator character ('=', '!', '<', '>') is not "
                "allowed for field %y", s, col);
        }
        return s;
    }

    #! Formats a float, number, int, or numeric string with every digit and no exponent
    private static string formatExactDecimal(auto val, string col) {
        string raw;
        switch (val.typeCode()) {
            case NT_INT:
                return sprintf("%d", val);
            case NT_FLOAT:
                if (val != val || val == @inf@ || val == -@inf@) {
                    throw "WHERE-ERROR", sprintf("non-finite float value %y for field %y", val, col);
                }
                raw = sprintf("%.15g", val);
                break;
            case NT_NUMBER:
                if (val.nanp() || val.infp()) {
                    throw "WHERE-ERROR", sprintf("non-finite number value %y for field %y", val, col);
                }
                raw = val.toString();
                break;
            case NT_STRING:
                if (val !~ /^[+-]?([0-9]+(\.[0-9]+)?|\.[0-9]+)$/) {
                    throw "WHERE-ERROR", sprintf("invalid numeric value %y for field %y", val, col);
                }
                return val;
            default:
                throw "WHERE-ERROR", sprintf("invalid numeric value of type %y (%y) for field %y", val.fullType(),
                    val, col);
        }
        if (raw !~ /[eE]/) {
            return raw;
        }
        *list<string> m = (raw =~ x/^([+-]?)([0-9]+)(?:\.([0-9]+))?[eE]([+-]?[0-9]+)$/);
        if (!m) {
            throw "WHERE-ERROR", sprintf("cannot format numeric value %y without exponent for field %y", val, col);
        }
        string sign = m[0];
        string digits = m[1] + (m[2] ?? "");
        int exp = m[3].toInt() - (m[2] ?? "").size();
        if (exp >= 0) {
            return sign + digits + strmul("0", exp);
        }
        int pos = digits.size() + exp;
        if (pos > 0) {
            return sign + digits.substr(0, pos) + "." + digits.substr(pos);
        }
        return sign + "0." + strmul("0", -pos) + digits;
    }

    #! updates a single record
    private updateSingleRecord(string id, hash<auto> set) {
        if (!id.val()) {
            throw "UPDATE-RECORDS-ERROR", "missing sys_id for record update";
        }
        string url = sprintf("%s/%s", uri_path, encode_url(id, True));
        # the exception argument of an error response includes the response; the response has the actual values
        # set on the server (which might be different from those requested) in response.result, which are not used
        rest.restPatch(url, set);
    }

    #! deletes a single record
    private deleteSingleRecord(string id) {
        if (!id.val()) {
            throw "DELETE-RECORDS-ERROR", "missing sys_id for record delete";
        }
        string url = sprintf("%s/%s", uri_path, encode_url(id, True));
        # the exception argument of an error response includes the response
        rest.restDel(url, NOTHING);
    }

    #! Retrieves the record type
    private getRecordInfoIntern() {
        foreach hash<auto> i in (meta.pairIterator()) {
            AbstractDataProviderType type;
            hash<auto> opts += {
                "qore.no_null": True,
            };
            switch (i.value.internal_type.value) {
                case "integer":
                    record_info.int_fields{i.key} = True;
                    type = i.value.mandatory == "true"
                        ? AbstractDataProviderType::get(SoftIntType, opts)
                        : AbstractDataProviderType::get(SoftIntOrNothingType, opts);
                    break;

                case "string":
                case "GUID":
                    if (i.value.max_length) {
                        opts."string.max_size_chars" = i.value.max_length.toInt();
                    }
                    type = i.value.mandatory == "true"
                        ? AbstractDataProviderType::get(SoftStringType, opts)
                        : AbstractDataProviderType::get(SoftStringOrNothingType, opts);
                    break;

                case "glide_date":
                case "glide_date_time":
                    record_info.date_time_fields{i.key} = True;
                    type = i.value.mandatory == "true"
                        ? AbstractDataProviderType::get(SoftDateType, opts)
                        : AbstractDataProviderType::get(SoftDateOrNothingType, opts);
                    break;

                case "boolean":
                    record_info.bool_fields{i.key} = True;
                    type = i.value.mandatory == "true"
                        ? AbstractDataProviderType::get(SoftBoolType, opts)
                        : AbstractDataProviderType::get(SoftBoolOrNothingType, opts);
                    break;

                default:
                    type = AbstractDataProviderType::get(AbstractDataProviderType::anyType, opts);
                    break;
            }
            # get description
            *string desc = i.value.column_label;
            record_info.field_types{i.key} = type.getBaseTypeName();
            record_info.record_type{i.key} = new QoreDataField(i.key, desc, type);
        }
    }

    #! Returns an equality comparison expression
    private hash<DataProviderExpression> getEqualityComparisonExpression(int role, hash<DataProviderInfo> info, string key,
            auto value) {
        return <DataProviderExpression>{
            "exp": info.expressions.eq.name,
            "args": (<DataProviderFieldReference>{"field": key},) + value,
        };
    }
}
}

namespace Priv {
hash<DataProviderExpressionInfo> sub sym(hash<DataProviderExpressionInfo> exp, string name) {
    exp.name = name;
    if (exp.args.size() > 1 && exp.args[0] == DataProviderSignatureAnyType) {
        exp.args[0] = DataProviderSignatureFieldType;
    }
    return exp;
}
}
