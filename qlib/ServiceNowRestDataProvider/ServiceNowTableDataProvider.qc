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
public hashdecl ServiceNowRestRecordInfo {
    #! The record type for the object
    hash<string, AbstractDataField> record_type;

    #! The ServiceNow type names of the fields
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
        #! Default single-page limit for update and delete mutations
        const DefaultMutationLimit = 10000;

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
        #! Dictionary internal_type values accepted in update and delete conditions
        const AllowedMutationFieldTypes = {
            "string": True,
            "integer": True,
            "boolean": True,
            "GUID": True,
            "reference": True,
        };

        #! Record info for the table
        hash<ServiceNowRestRecordInfo> record_info();

        #! URI path prefix
        string uri_path = "table/";
    }

    #! Validates a ServiceNow table name (ASCII letters, digits, and underscores only)
    /** @param name the table name to validate
        @return the validated table name
        @throw PATH-ERROR the table name is empty or contains characters other than ASCII letters, digits, and
        underscores

        @since %ServiceNowRestDataProvider 2.7
    */
    static string checkTableName(string name) {
        if (name !~ /^[A-Za-z0-9_]+\z/) {
            throw "PATH-ERROR", sprintf("%y is not a valid ServiceNow table name", name);
        }
        return name;
    }

    #! Creates the object from the arguments
    constructor(ServiceNowRestClientIo rest, string name, hash<auto> access, hash<auto> meta)
            : ServiceNowRestDataProviderBase(rest){
        self.name = ServiceNowTableDataProvider::checkTableName(name);
        self.access = access;
        self.meta = SysColumns + meta;
        uri_path += encode_url(self.name, True);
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

    #! Each record has the ID field \c sys_id, also when the description of the table does not list it
    bool searchAcceptsForeignField(string field) {
        return field == "sys_id";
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
        hash<auto> resp = rest.restPost(uri_path, formatWriteRecord(rec));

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

        @note Update selects matching records first (requesting \c sys_id and all condition fields with
        \c sysparm_display_value=false and \c sysparm_exclude_reference_link=true), verifies every returned record
        against every condition (including single-record XML responses arriving as a hash and validating every
        returned \c sys_id as 1 to 64 characters of \c [A-Za-z0-9_-] with no duplicates), enforces \c max_records,
        and refuses selections spanning more than one page before issuing any PATCH request. Values containing \c &,
        \c +, \c %, or \c # are URL-encoded so they match the exact record named, booleans are sent as \c true /
        \c false, single-element \c in is sent as \c = (so a single text containing a comma matches that exact text),
        and integer strings with leading zeros (such as \c "01") are normalized to integer values. The single-page
        limit is detected when the server returns more records than the page limit or sets \c X-Total-Count or
        \c Link (\c rel="next") headers; a page truncated by the service at or below the page limit without those
        headers cannot be detected. A record modified by another client between the verification step and its own
        update request is not detected.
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

        @note Delete selects matching records first (requesting \c sys_id and all condition fields with
        \c sysparm_display_value=false and \c sysparm_exclude_reference_link=true), verifies every returned record
        against every condition (including single-record XML responses arriving as a hash and validating every
        returned \c sys_id as 1 to 64 characters of \c [A-Za-z0-9_-] with no duplicates), enforces \c max_records,
        and refuses selections spanning more than one page before issuing any DELETE request. Values containing \c &,
        \c +, \c %, or \c # are URL-encoded so they match the exact record named, booleans are sent as \c true /
        \c false, single-element \c in is sent as \c = (so a single text containing a comma matches that exact text),
        and integer strings with leading zeros (such as \c "01") are normalized to integer values. The single-page
        limit is detected when the server returns more records than the page limit or sets \c X-Total-Count or
        \c Link (\c rel="next") headers; a page truncated by the service at or below the page limit without those
        headers cannot be detected. A record modified by another client between the verification step and its own
        delete request is not detected.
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

    #! Returns the single-page record limit for update and delete mutations
    private int getMutationPageLimit() {
        return DefaultMutationLimit;
    }

    #! Selects and verifies record sys_ids for update or delete using strict condition validation
    private list<string> selectRecordIdsForMutation(*hash<DataProviderExpression> where_cond,
            *hash<auto> search_options) {
        if (!where_cond) {
            throw "WHERE-ERROR", "ServiceNow update and delete require a non-empty search condition";
        }
        int page_limit = getMutationPageLimit();
        if (exists search_options.columns) {
            throw "SEARCH-OPTION-ERROR", "the 'columns' search option is not supported for ServiceNow update or delete";
        }
        if (exists search_options.groupby) {
            throw "SEARCH-OPTION-ERROR", "the 'groupby' search option is not supported for ServiceNow update or delete";
        }
        if (exists search_options.limit) {
            if (search_options.limit < 0) {
                throw "SEARCH-OPTION-ERROR", sprintf("invalid negative limit %d", search_options.limit);
            }
            if (search_options.limit > page_limit) {
                throw "SEARCH-OPTION-ERROR", sprintf("limit %d exceeds the single-page mutation limit of %d",
                    search_options.limit, page_limit);
            }
        }
        if (exists search_options.offset && search_options.offset < 0) {
            throw "SEARCH-OPTION-ERROR", sprintf("invalid negative offset %d", search_options.offset);
        }
        if (exists search_options.max_records && search_options.max_records < 0) {
            throw "SEARCH-OPTION-ERROR", sprintf("invalid negative max_records %d", search_options.max_records);
        }

        list<hash<auto>> preds = ();
        string safe_query = collectSafeMutationPredicates(where_cond, \preds);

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
        if (exists search_options.limit && !search_options.limit) {
            return ();
        }

        hash<string, bool> field_set = {"sys_id": True};
        foreach hash<auto> p in (preds) {
            field_set{p.col} = True;
        }

        bool has_limit = exists search_options.limit && search_options.limit > 0;
        bool has_max = exists search_options.max_records && search_options.max_records > 0;
        int fetch_limit;
        if (has_limit) {
            fetch_limit = (has_max && search_options.max_records < search_options.limit)
                ? (search_options.max_records + 1)
                : search_options.limit;
        } else {
            int cap = (has_max && search_options.max_records < page_limit)
                ? search_options.max_records
                : page_limit;
            fetch_limit = cap + 1;
        }

        string filter = "sysparm_display_value=false&sysparm_exclude_reference_link=true"
            "&sysparm_fields=" + encode_url((keys field_set).join(","), True)
            + "&sysparm_query=" + encode_url(query_parts.join("^"), True)
            + sprintf("&sysparm_limit=%d", fetch_limit);
        if (exists search_options.offset && search_options.offset > 0) {
            filter += sprintf("&sysparm_offset=%d", search_options.offset);
        }

        string uri = uri_path + "?" + filter;
        hash<RestClient::RestResponseInfo> resp = rest.restGet(uri);
        auto raw_result;
        if (resp.body.typeCode() == NT_HASH && resp.body.response.typeCode() == NT_HASH) {
            raw_result = resp.body.response.result;
        } else if (exists resp.body && (resp.body.typeCode() != NT_HASH
                || (exists resp.body.response && resp.body.response.typeCode() != NT_HASH))) {
            throw "WHERE-ERROR", sprintf("unexpected ServiceNow response envelope of type %y; refusing to modify "
                "any records", resp.body.fullType());
        }
        list<auto> rows;
        if (!exists raw_result) {
            rows = ();
        } else if (raw_result.typeCode() == NT_HASH) {
            # XML responses have no list wrapper for a single <result>, so wrap it in a list and run all checks
            rows = (raw_result,);
        } else if (raw_result.typeCode() == NT_LIST) {
            rows = raw_result;
        } else {
            throw "WHERE-ERROR", sprintf("unexpected ServiceNow selection response of type %y; refusing to modify "
                "any records", raw_result.fullType());
        }

        if (has_max && rows.size() > search_options.max_records) {
            throw "MAX-RECORDS-EXCEEDED", sprintf("the maximum number of records (max_records = %d) would be "
                "exceeded by a mutation matching at least %d records; no records were modified",
                search_options.max_records, rows.size());
        }

        if (has_limit) {
            if (rows.size() > search_options.limit) {
                throw "WHERE-ERROR", sprintf("ServiceNow returned %d records exceeding requested limit %d; refusing "
                    "to modify any records", rows.size(), search_options.limit);
            }
        } else {
            if (rows.size() > page_limit) {
                throw "WHERE-ERROR", sprintf("ServiceNow selection exceeds the single-page mutation limit of %d "
                    "records; refusing to modify any records", page_limit);
            }
            int offset = search_options.offset ?? 0;
            *string total_hdr = resp.headers."x-total-count";
            if (total_hdr.val() && total_hdr =~ /\A[0-9]+\z/ && total_hdr.toInt() > (rows.size() + offset)) {
                throw "WHERE-ERROR", "ServiceNow selection spans more than one page (X-Total-Count exceeds returned "
                    "records); refusing to modify any records";
            }
            *string link_hdr = resp.headers.link;
            if (link_hdr.val() && link_hdr =~ /rel="next"/i) {
                throw "WHERE-ERROR", "ServiceNow selection spans more than one page (Link rel=\"next\" present); "
                    "refusing to modify any records";
            }
        }

        hash<string, bool> seen_ids = {};
        list<string> ids = ();
        foreach auto row in (rows) {
            if (row.typeCode() != NT_HASH) {
                throw "WHERE-ERROR", sprintf("returned ServiceNow record has type %y instead of hash; refusing to "
                    "modify any records", row.fullType());
            }
            if (!row.hasKey("sys_id") || row.sys_id.typeCode() != NT_STRING
                    || row.sys_id !~ /\A[A-Za-z0-9_-]{1,64}\z/) {
                throw "WHERE-ERROR", "returned ServiceNow record is missing or has an invalid 'sys_id'; refusing to "
                    "modify any records";
            }
            if (seen_ids{row.sys_id}) {
                throw "WHERE-ERROR", "returned ServiceNow selection contains a duplicate 'sys_id'; refusing to "
                    "modify any records";
            }
            seen_ids{row.sys_id} = True;
            foreach hash<auto> p in (preds) {
                verifyReturnedRecordField(row, p.col, p.ftype, p.norm_val);
            }
            push ids, row.sys_id;
        }
        return ids;
    }

    #! Validates plain column names on this table for mutation orderby options
    private list<string> validateMutationColumns(softlist<auto> coll) {
        list<string> cols = ();
        foreach auto c in (coll) {
            if (c.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("invalid column of type %y (%y)", c.fullType(), c);
            }
            validatePlainTableFieldName(c);
            push cols, c;
        }
        return cols;
    }

    #! Validates that a column name is a known plain field of this table (no dotted paths)
    private validatePlainTableFieldName(string col) {
        if (!col.val()) {
            throw "WHERE-ERROR", "field name cannot be empty";
        }
        if (col.find(".") >= 0) {
            throw "WHERE-ERROR", sprintf("linked field path %y is not allowed for ServiceNow update or delete", col);
        }
        if (col !~ /\A[A-Za-z_][A-Za-z0-9_]*\z/) {
            throw "WHERE-ERROR", sprintf("invalid ServiceNow field name %y", col);
        }
        if (!record_info.record_type.hasKey(col) && col != "sys_id") {
            throw "WHERE-ERROR", sprintf("unknown ServiceNow field %y; known fields: %y", col,
                keys record_info.record_type);
        }
    }

    #! Validates that a condition field is an allowlisted non-virtual dictionary type and returns its type name
    private string validateMutationConditionField(string col) {
        validatePlainTableFieldName(col);
        if (meta.hasKey(col) && meta{col}.typeCode() == NT_HASH) {
            hash<auto> fm = meta{col};
            if (fm.virtual == "true" || fm.virtual === True
                    || fm.calculated == "true" || fm.calculated === True
                    || fm.function_field == "true" || fm.function_field === True) {
                throw "WHERE-ERROR", sprintf("virtual or calculated field %y is not allowed for ServiceNow update or "
                    "delete", col);
            }
        }
        *string raw_type;
        if (meta.hasKey(col) && meta{col}.typeCode() == NT_HASH
                && meta{col}.internal_type.typeCode() == NT_HASH
                && meta{col}.internal_type.value.typeCode() == NT_STRING) {
            raw_type = meta{col}.internal_type.value;
        } else if (col == "sys_id" && (!meta.hasKey(col) || !exists meta{col}.internal_type)) {
            raw_type = "GUID";
        }
        if (!raw_type.val() || !AllowedMutationFieldTypes{raw_type}) {
            throw "WHERE-ERROR", sprintf("field %y with dictionary type %y is not allowed for ServiceNow update or "
                "delete; allowed types: %y", col, raw_type ?? "missing", keys AllowedMutationFieldTypes);
        }
        return raw_type;
    }

    #! Builds a safe ServiceNow encoded query and collects normalized predicates for post-fetch verification
    private string collectSafeMutationPredicates(hash<DataProviderExpression> exp, reference<list<hash<auto>>> preds) {
        if (exp.exp == DP_OP_AND) {
            if (!exists exp.args || !exp.args.size()) {
                throw "WHERE-ERROR", "empty AND condition is not allowed for ServiceNow update or delete";
            }
            list<string> parts = ();
            foreach auto child in (exp.args) {
                if (!(child instanceof hash<DataProviderExpression>)) {
                    throw "WHERE-ERROR", sprintf("AND requires expression arguments; got %y", child.fullType());
                }
                push parts, collectSafeMutationPredicates(cast<hash<DataProviderExpression>>(child), \preds);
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
        string col = fref.field;
        string ftype = validateMutationConditionField(col);

        auto raw_val;
        if (exp.exp == QUERY_OP_EQ) {
            if (exp.args[1].typeCode() == NT_LIST) {
                throw "WHERE-ERROR", "operator '==' does not accept a list value";
            }
            raw_val = exp.args[1];
        } else {
            # QUERY_OP_IN: only a single-element list is accepted and emitted as '=' so no operator can grow out of
            # the value (e.g. 'IN' + 'STANCEOF...' -> 'INSTANCEOF')
            if (exp.args[1].typeCode() != NT_LIST || exp.args[1].size() != 1) {
                throw "WHERE-ERROR", sprintf("operator 'in' requires a single-element list for ServiceNow update or "
                    "delete; got %d elements", exp.args[1].typeCode() == NT_LIST ? exp.args[1].size() : 0);
            }
            raw_val = exp.args[1][0];
        }

        hash<auto> norm = normalizeMutationValue(col, ftype, raw_val);
        push preds, {
            "col": col,
            "ftype": ftype,
            "norm_val": norm.norm_val,
        };
        return sprintf("%s=%s", col, norm.query_val);
    }

    #! Parses an exact signed 64-bit integer string without overflow
    private static int parseExactIntString(string s, string col, bool from_response = False) {
        if (s !~ /\A[+-]?[0-9]+\z/) {
            if (from_response) {
                throw "WHERE-ERROR", sprintf("returned ServiceNow record has invalid integer value on field %y; "
                    "refusing to modify any records", col);
            }
            throw "WHERE-ERROR", sprintf("invalid integer value %y for field %y", s, col);
        }
        int iv = s.toInt();
        string canon = sprintf("%d", iv);
        string stripped = regex_subst(s, "^\\+", "");
        if (stripped =~ /\A-0+\z/ || stripped =~ /\A0+\z/) {
            stripped = "0";
        } else if (stripped =~ /\A-0+([1-9][0-9]*)\z/) {
            stripped = "-" + (stripped =~ x/\A-0+([1-9][0-9]*)\z/)[0];
        } else if (stripped =~ /\A0+([1-9][0-9]*)\z/) {
            stripped = (stripped =~ x/\A0+([1-9][0-9]*)\z/)[0];
        }
        if (stripped != canon) {
            if (from_response) {
                throw "WHERE-ERROR", sprintf("returned ServiceNow record has out-of-range integer on field %y; "
                    "refusing to modify any records", col);
            }
            throw "WHERE-ERROR", sprintf("integer value %y out of range for field %y", s, col);
        }
        return iv;
    }

    #! Validates and normalizes a plain value for a safe ServiceNow mutation query
    private static hash<auto> normalizeMutationValue(string col, string ftype, auto val) {
        if (!exists val || val.typeCode() == NT_NULL) {
            throw "WHERE-ERROR", sprintf("unset or NULL value is not allowed for field %y in ServiceNow update or "
                "delete", col);
        }
        int tc = val.typeCode();
        if (tc == NT_HASH || tc == NT_OBJECT || tc == NT_LIST || tc == NT_BINARY
                || tc == NT_DATE || tc == NT_FLOAT || tc == NT_NUMBER) {
            throw "WHERE-ERROR", sprintf("unsupported value of type %y for field %y in ServiceNow update or delete",
                val.fullType(), col);
        }

        switch (ftype) {
            case "boolean": {
                if (tc == NT_BOOLEAN) {
                    return {"query_val": val ? "true" : "false", "norm_val": val};
                }
                if (tc == NT_STRING && (val == "true" || val == "false")) {
                    return {"query_val": val, "norm_val": val == "true"};
                }
                throw "WHERE-ERROR", sprintf("invalid boolean value %y for field %y; expected True, False, "
                    "\"true\", or \"false\"", val, col);
            }

            case "integer": {
                if (tc == NT_INT) {
                    return {"query_val": sprintf("%d", val), "norm_val": val};
                }
                if (tc == NT_STRING) {
                    int iv = parseExactIntString(val, col);
                    return {"query_val": sprintf("%d", iv), "norm_val": iv};
                }
                throw "WHERE-ERROR", sprintf("invalid integer value of type %y for field %y", val.fullType(), col);
            }

            case "GUID":
            case "reference": {
                if (tc != NT_STRING || val !~ /\A[0-9a-fA-F]{32}\z/) {
                    throw "WHERE-ERROR", sprintf("field %y of type %y requires a 32-character hexadecimal identifier",
                        col, ftype);
                }
                string lv = val.lwr();
                return {"query_val": lv, "norm_val": lv};
            }

            case "string": {
                if (tc != NT_STRING) {
                    throw "WHERE-ERROR", sprintf("unsupported value of type %y for string field %y in ServiceNow "
                        "update or delete", val.fullType(), col);
                }
                if (!val.val()) {
                    throw "WHERE-ERROR", sprintf("empty value is not allowed for field %y in ServiceNow update or "
                        "delete", col);
                }
                if (val.find("\0") >= 0) {
                    throw "WHERE-ERROR", sprintf("NUL byte in value for field %y is not allowed", col);
                }
                if (val =~ /\A[\s\p{Z}\p{Cc}\x{feff}]/u || val =~ /[\s\p{Z}\p{Cc}\x{feff}]\z/u) {
                    throw "WHERE-ERROR", sprintf("value with leading or trailing whitespace or control characters "
                        "is not allowed for field %y in ServiceNow update or delete", col);
                }
                if (val.lwr() == "null") {
                    throw "WHERE-ERROR", sprintf("literal 'NULL' value is not allowed for field %y in ServiceNow "
                        "update or delete", col);
                }
                if (val.find("^") >= 0) {
                    throw "WHERE-ERROR", sprintf("'^' in value for field %y is not allowed: ServiceNow provides no "
                        "escape character for '^' in encoded queries", col);
                }
                if (val =~ /\A\s*javascript:/i) {
                    throw "WHERE-ERROR", sprintf("value starting with 'javascript:' is not allowed for field %y", col);
                }
                if (val =~ /\A[=!<>]/) {
                    throw "WHERE-ERROR", sprintf("value starting with an operator character ('=', '!', '<', '>') is "
                        "not allowed for field %y", col);
                }
                return {"query_val": val, "norm_val": val};
            }
        }
        throw "WHERE-ERROR", sprintf("unsupported field type %y for field %y", ftype, col);
    }

    #! Verifies a single returned record field against a normalized condition predicate without leaking values
    private static verifyReturnedRecordField(hash<auto> row, string col, string ftype, auto expected) {
        if (!row.hasKey(col) || !exists row{col}) {
            throw "WHERE-ERROR", sprintf("returned ServiceNow record is missing required condition field %y; "
                "refusing to modify any records", col);
        }
        auto actual = row{col};
        int tc = actual.typeCode();

        switch (ftype) {
            case "boolean": {
                bool actual_bool;
                if (tc == NT_BOOLEAN) {
                    actual_bool = actual;
                } else if (tc == NT_STRING && (actual == "true" || actual == "false")) {
                    actual_bool = actual == "true";
                } else {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record has invalid boolean value on field %y; "
                        "refusing to modify any records", col);
                }
                if (actual_bool != expected) {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record does not match boolean condition on "
                        "field %y; refusing to modify any records", col);
                }
                return;
            }

            case "integer": {
                int actual_int;
                if (tc == NT_INT) {
                    actual_int = actual;
                } else if (tc == NT_STRING) {
                    actual_int = parseExactIntString(actual, col, True);
                } else {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record has invalid integer value on field %y; "
                        "refusing to modify any records", col);
                }
                if (actual_int != expected) {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record does not match integer condition on "
                        "field %y; refusing to modify any records", col);
                }
                return;
            }

            case "GUID":
            case "reference": {
                if (tc != NT_STRING || actual !~ /\A[0-9a-fA-F]{32}\z/) {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record has invalid identifier value on field "
                        "%y; refusing to modify any records", col);
                }
                if (actual.lwr() != expected) {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record does not match identifier condition on "
                        "field %y; refusing to modify any records", col);
                }
                return;
            }

            case "string": {
                if (tc != NT_STRING) {
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record has non-string value on field %y; "
                        "refusing to modify any records", col);
                }
                if (actual != expected) {
                    if (actual.lwr() == expected.lwr()) {
                        throw "WHERE-ERROR", sprintf("returned ServiceNow record differs in upper/lower case on "
                            "field %y; refusing to modify any records", col);
                    }
                    if (trim(actual) == trim(expected)) {
                        throw "WHERE-ERROR", sprintf("returned ServiceNow record differs in whitespace on field %y; "
                            "refusing to modify any records", col);
                    }
                    throw "WHERE-ERROR", sprintf("returned ServiceNow record does not match condition on field %y; "
                        "refusing to modify any records", col);
                }
                return;
            }
        }
        throw "WHERE-ERROR", sprintf("unsupported field type %y for field %y", ftype, col);
    }

    #! Returns the URI path of a record
    /** @param id the ID of the record

        @return the path, in which the ID is always one segment

        @throw PATH-ERROR the ID is empty, \c "." or \c "..", which do not name anything in a path
    */
    private string getRecordPath(string id) {
        if (id == "" || id == "." || id == "..") {
            throw "PATH-ERROR", sprintf("%y cannot be used as a name in a request path", id);
        }
        return sprintf("%s/%s", uri_path, encode_url(id, True));
    }

    #! Formats date/time fields in a record for ServiceNow Table API write requests (POST/PATCH)
    /** With the default \c sysparm_input_display_value=false, ServiceNow expects \c glide_date_time values in UTC as
        \c YYYY-MM-DD \c HH:mm:SS and \c glide_date values as their own calendar day \c YYYY-MM-DD.  Date/time strings
        without a timezone offset are interpreted as UTC.
    */
    private hash<auto> formatWriteRecord(hash<auto> rec) {
        hash<auto!> out = {};
        out += rec;
        TimeZone utc(0);
        foreach hash<auto> kv in (rec.pairIterator()) {
            *string ftype = record_info.field_types{kv.key};
            if (ftype != "glide_date" && ftype != "glide_date_time") {
                continue;
            }
            if (kv.value.typeCode() == NT_DATE && !kv.value.relative()) {
                out{kv.key} = ftype == "glide_date"
                    ? kv.value.format("YYYY-MM-DD")
                    : utc.date(kv.value).format("YYYY-MM-DD HH:mm:SS");
            } else if (kv.value.typeCode() == NT_STRING && kv.value.val()) {
                date d = utc.date(kv.value);
                if (!d.relative()) {
                    out{kv.key} = ftype == "glide_date"
                        ? d.format("YYYY-MM-DD")
                        : utc.date(d).format("YYYY-MM-DD HH:mm:SS");
                }
            }
        }
        return out;
    }

    #! updates a single record
    private updateSingleRecord(string id, hash<auto> set) {
        if (!id.val()) {
            throw "UPDATE-RECORDS-ERROR", "missing sys_id for record update";
        }
        string url = getRecordPath(id);
        # the exception argument of an error response includes the response; the response has the actual values
        # set on the server (which might be different from those requested) in response.result, which are not used
        rest.restPatch(url, formatWriteRecord(set));
    }

    #! deletes a single record
    private deleteSingleRecord(string id) {
        if (!id.val()) {
            throw "DELETE-RECORDS-ERROR", "missing sys_id for record delete";
        }
        string url = getRecordPath(id);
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
                    opts."date.input_timezone" = new TimeZone(0);
                    type = i.value.mandatory == "true"
                        ? new QoreSoftDateDataType(opts)
                        : new QoreSoftDateOrNothingDataType(opts);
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
            # the service can give a field without a type
            if (*string type_name = i.value.internal_type.value) {
                record_info.field_types{i.key} = type_name;
            }
            record_info.record_type{i.key} = new QoreDataField(i.key, desc, type);
        }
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
